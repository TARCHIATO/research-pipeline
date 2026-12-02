#include "core/JournalSegmentCatalog.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

#include "core/PortableBinary.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace core::journal {
namespace {

constexpr std::array<std::uint8_t, 8> magic{
    'L', 'O', 'B', 'S', 'E', 'G', '1', 0};
constexpr std::uint8_t has_events_flag = 1;

using Error = JournalSegmentCatalogError;
using lob::utils::Sha256;

Sha256::Digest digest(std::span<const std::uint8_t> bytes) noexcept {
    Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

bool all_zero(const Sha256::Digest& value) noexcept {
    return std::all_of(value.begin(), value.end(),
                       [](std::uint8_t byte) { return byte == 0; });
}

Error validate(const JournalSegmentCatalog& catalog,
               const JournalSegmentCatalogLimits& limits) noexcept {
    if (catalog.segments.empty() ||
        catalog.segments.size() > limits.maximum_segments ||
        catalog.segments.size() > std::numeric_limits<std::uint32_t>::max()) {
        return catalog.segments.empty() ? Error::InvalidStructure
                                        : Error::LimitExceeded;
    }
    const auto count = static_cast<std::uint64_t>(catalog.segments.size());
    if (count > (std::numeric_limits<std::uint64_t>::max() -
                 JournalSegmentCatalogCodec::header_size -
                 JournalSegmentCatalogCodec::footer_size) /
                    JournalSegmentCatalogCodec::descriptor_size ||
        JournalSegmentCatalogCodec::header_size +
                count * JournalSegmentCatalogCodec::descriptor_size +
                JournalSegmentCatalogCodec::footer_size >
            limits.maximum_catalog_bytes) {
        return Error::LimitExceeded;
    }

    std::optional<lob::domain::SourceIdentity> source;
    std::optional<std::uint64_t> last_sequence;
    for (std::size_t index = 0; index < catalog.segments.size(); ++index) {
        const auto& segment = catalog.segments[index];
        const bool final = index + 1 == catalog.segments.size();
        if (segment.state != JournalSegmentState::Sealed &&
            segment.state != JournalSegmentState::Active) {
            return Error::InvalidStructure;
        }
        if (segment.state == JournalSegmentState::Active && !final) {
            return Error::ContinuityViolation;
        }
        if (index == 0) {
            if ((segment.segment_id == 0 &&
                 !all_zero(segment.previous_segment_digest)) ||
                (segment.segment_id != 0 &&
                 all_zero(segment.previous_segment_digest))) {
                return Error::ContinuityViolation;
            }
        } else {
            const auto& previous = catalog.segments[index - 1];
            if (previous.segment_id == std::numeric_limits<std::uint64_t>::max() ||
                segment.segment_id != previous.segment_id + 1 ||
                segment.previous_segment_digest != previous.content_digest) {
                return Error::ContinuityViolation;
            }
        }

        if (segment.event_count == 0) {
            Sha256 empty;
            if (!final || segment.state != JournalSegmentState::Active ||
                segment.committed_bytes != 0 || segment.first_journal_sequence ||
                segment.last_journal_sequence || segment.source ||
                segment.content_digest != empty.finish()) {
                return Error::InvalidStructure;
            }
            continue;
        }
        if (segment.committed_bytes == 0 || !segment.first_journal_sequence ||
            !segment.last_journal_sequence || !segment.source ||
            all_zero(segment.content_digest) ||
            *segment.first_journal_sequence >
                std::numeric_limits<std::uint64_t>::max() -
                    (segment.event_count - 1) ||
            *segment.last_journal_sequence !=
                *segment.first_journal_sequence + segment.event_count - 1) {
            return Error::InvalidStructure;
        }
        if (source && *source != *segment.source) {
            return Error::ContinuityViolation;
        }
        if (last_sequence &&
            (*last_sequence == std::numeric_limits<std::uint64_t>::max() ||
             *segment.first_journal_sequence != *last_sequence + 1)) {
            return Error::ContinuityViolation;
        }
        source = segment.source;
        last_sequence = segment.last_journal_sequence;
    }
    return Error::None;
}

JournalSegmentCatalogDecodeResult failure(Error error) noexcept {
    return {std::nullopt, error};
}

bool inject_failure(core::IPersistenceBoundaryObserver* observer,
                    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

#ifndef _WIN32
bool write_synced(const std::string& path,
                  std::span<const std::uint8_t> bytes,
                  core::IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(),
                          O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    if (inject_failure(
            observer, core::PersistenceOperation::JournalCatalogTemporaryWrite)) {
        ::close(fd);
        return false;
    }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto written =
            ::write(fd, bytes.data() + offset, bytes.size() - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            ::close(fd);
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (observer != nullptr) {
        observer->reached(
            core::PersistenceBoundary::JournalCatalogTemporaryWritten);
    }
    const bool synced =
        !inject_failure(
            observer, core::PersistenceOperation::JournalCatalogTemporarySync) &&
        ::fsync(fd) == 0;
    if (synced && observer != nullptr) {
        observer->reached(
            core::PersistenceBoundary::JournalCatalogTemporarySynced);
    }
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::JournalCatalogTemporaryClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer != nullptr) {
        observer->reached(
            core::PersistenceBoundary::JournalCatalogTemporaryClosed);
    }
    return true;
}

bool sync_backup(const std::string& path,
                 core::IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    const bool synced =
        !inject_failure(
            observer, core::PersistenceOperation::JournalCatalogBackupSync) &&
        ::fsync(fd) == 0;
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::JournalCatalogBackupClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer != nullptr) {
        observer->reached(core::PersistenceBoundary::JournalCatalogBackupSynced);
    }
    return true;
}

bool sync_parent(const std::string& path,
                 core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        const bool synced =
            !inject_failure(
                observer,
                core::PersistenceOperation::JournalCatalogDirectorySync) &&
            ::fsync(fd) == 0;
        const bool close_failed = inject_failure(
            observer, core::PersistenceOperation::JournalCatalogDirectoryClose);
        const bool closed = ::close(fd) == 0;
        if (!synced || !closed || close_failed) return false;
        if (observer != nullptr) {
            observer->reached(
                core::PersistenceBoundary::JournalCatalogDirectorySynced);
        }
        return true;
    } catch (...) {
        return false;
    }
}
#endif

bool publish(const std::string& path, std::span<const std::uint8_t> bytes,
             std::size_t retention_count,
             core::IPersistenceBoundaryObserver* observer) {
    if (path.empty() || retention_count == 0 ||
        retention_count > JournalSegmentCatalogFile::maximum_retention_count) {
        return false;
    }
    const std::string temporary = path + ".tmp";
#ifndef _WIN32
    if (!write_synced(temporary, bytes, observer)) return false;
#else
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    output.flush();
    if (!output) return false;
    output.close();
#endif
    std::error_code error;
    for (std::size_t index = retention_count; index > 1; --index) {
        const auto older = path + ".bak." + std::to_string(index - 1);
        const auto newer = path + ".bak." + std::to_string(index);
        const bool exists = std::filesystem::exists(older, error);
        if (error) return false;
        if (exists) {
            if (inject_failure(
                    observer,
                    core::PersistenceOperation::
                        JournalCatalogBackupRotationRename)) {
                return false;
            }
            std::filesystem::rename(older, newer, error);
            if (error) return false;
        }
    }
    if (observer != nullptr) {
        observer->reached(
            core::PersistenceBoundary::JournalCatalogBackupsRotated);
    }
    const bool primary_exists = std::filesystem::exists(path, error);
    if (error) return false;
    if (primary_exists) {
        if (inject_failure(
                observer,
                core::PersistenceOperation::JournalCatalogPreviousCopy)) {
            return false;
        }
        const auto backup = path + ".bak.1";
        std::filesystem::copy_file(
            path, backup, std::filesystem::copy_options::overwrite_existing,
            error);
        if (error) return false;
        if (observer != nullptr) {
            observer->reached(
                core::PersistenceBoundary::JournalCatalogPreviousCopied);
        }
#ifndef _WIN32
        if (!sync_backup(backup, observer)) return false;
#endif
    }
    if (inject_failure(
            observer, core::PersistenceOperation::JournalCatalogPublishRename)) {
        return false;
    }
    std::filesystem::rename(temporary, path, error);
    if (error) return false;
    if (observer != nullptr) {
        observer->reached(core::PersistenceBoundary::JournalCatalogPublished);
    }
#ifndef _WIN32
    return sync_parent(path, observer);
#else
    return true;
#endif
}

}  // namespace

std::optional<std::vector<std::uint8_t>> JournalSegmentCatalogCodec::encode(
    const JournalSegmentCatalog& catalog,
    const JournalSegmentCatalogLimits& limits) {
    if (validate(catalog, limits) != Error::None) return std::nullopt;
    const std::uint64_t total_bytes =
        header_size + catalog.segments.size() * descriptor_size + footer_size;
    portable::BinaryWriter writer(static_cast<std::size_t>(total_bytes));
    writer.raw(magic);
    writer.u32(format_version);
    writer.u32(header_size);
    writer.u64(total_bytes);
    writer.u64(catalog.generation);
    writer.u32(static_cast<std::uint32_t>(catalog.segments.size()));
    writer.u32(descriptor_size);
    constexpr std::array<std::uint8_t, 8> header_reserved{};
    writer.raw(header_reserved);
    for (const auto& segment : catalog.segments) {
        writer.u64(segment.segment_id);
        writer.u8(static_cast<std::uint8_t>(segment.state));
        writer.u8(segment.event_count == 0 ? 0 : has_events_flag);
        constexpr std::array<std::uint8_t, 6> record_reserved{};
        writer.raw(record_reserved);
        writer.u64(segment.committed_bytes);
        writer.u64(segment.event_count);
        writer.u64(segment.first_journal_sequence.value_or(0));
        writer.u64(segment.last_journal_sequence.value_or(0));
        writer.source_identity(
            segment.source.value_or(lob::domain::SourceIdentity{}));
        writer.raw(record_reserved);
        writer.raw(segment.content_digest);
        writer.raw(segment.previous_segment_digest);
    }
    if (writer.bytes().size() != total_bytes - footer_size) return std::nullopt;
    writer.raw(digest(writer.bytes()));
    if (writer.bytes().size() != total_bytes) return std::nullopt;
    return writer.take();
}

JournalSegmentCatalogDecodeResult JournalSegmentCatalogCodec::decode(
    std::span<const std::uint8_t> bytes,
    const JournalSegmentCatalogLimits& limits) noexcept {
    if (bytes.size() < header_size) return failure(Error::Truncated);
    portable::BinaryReader header{bytes.first(header_size)};
    std::array<std::uint8_t, 8> decoded_magic{};
    std::array<std::uint8_t, 8> reserved{};
    std::uint32_t version = 0, decoded_header = 0, count = 0, record_size = 0;
    std::uint64_t total_bytes = 0;
    JournalSegmentCatalog catalog;
    if (!header.raw(decoded_magic) || !header.u32(version) ||
        !header.u32(decoded_header) || !header.u64(total_bytes) ||
        !header.u64(catalog.generation) || !header.u32(count) ||
        !header.u32(record_size) || !header.raw(reserved) || !header.finish()) {
        return failure(Error::Truncated);
    }
    if (decoded_magic != magic || version != format_version) {
        return failure(Error::UnsupportedFormat);
    }
    if (decoded_header != header_size || record_size != descriptor_size ||
        reserved != std::array<std::uint8_t, 8>{} || count == 0) {
        return failure(Error::InvalidStructure);
    }
    if (count > limits.maximum_segments || total_bytes > limits.maximum_catalog_bytes) {
        return failure(Error::LimitExceeded);
    }
    const std::uint64_t expected =
        header_size + static_cast<std::uint64_t>(count) * descriptor_size +
        footer_size;
    if (total_bytes != expected) return failure(Error::InvalidStructure);
    if (bytes.size() < total_bytes) return failure(Error::Truncated);
    if (bytes.size() > total_bytes) return failure(Error::TrailingBytes);
    Sha256::Digest stored_digest{};
    std::copy_n(bytes.data() + total_bytes - footer_size,
                stored_digest.size(), stored_digest.data());
    if (stored_digest != digest(bytes.first(bytes.size() - footer_size))) {
        return failure(Error::DigestMismatch);
    }

    portable::BinaryReader records{bytes.subspan(
        header_size, bytes.size() - header_size - footer_size)};
    catalog.segments.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        JournalSegmentDescriptor segment;
        std::uint8_t state = 0, flags = 0;
        std::array<std::uint8_t, 6> first_reserved{}, second_reserved{};
        std::uint64_t first = 0, last = 0;
        lob::domain::SourceIdentity source{};
        if (!records.u64(segment.segment_id) || !records.u8(state) ||
            !records.u8(flags) || !records.raw(first_reserved) ||
            !records.u64(segment.committed_bytes) ||
            !records.u64(segment.event_count) || !records.u64(first) ||
            !records.u64(last) || !records.source_identity(source) ||
            !records.raw(second_reserved) ||
            !records.raw(segment.content_digest) ||
            !records.raw(segment.previous_segment_digest)) {
            return failure(Error::Truncated);
        }
        if ((flags & ~has_events_flag) != 0 ||
            first_reserved != std::array<std::uint8_t, 6>{} ||
            second_reserved != std::array<std::uint8_t, 6>{}) {
            return failure(Error::InvalidStructure);
        }
        segment.state = static_cast<JournalSegmentState>(state);
        if ((flags & has_events_flag) != 0) {
            segment.first_journal_sequence = first;
            segment.last_journal_sequence = last;
            segment.source = source;
        } else if (first != 0 || last != 0 ||
                   source != lob::domain::SourceIdentity{}) {
            return failure(Error::InvalidStructure);
        }
        catalog.segments.push_back(std::move(segment));
    }
    if (!records.finish()) return failure(Error::InvalidStructure);
    const auto validated = validate(catalog, limits);
    if (validated != Error::None) return failure(validated);
    return {std::move(catalog), Error::None};
}

std::optional<lob::utils::Sha256::Digest>
JournalSegmentCatalogCodec::artifact_digest(
    const JournalSegmentCatalog& catalog,
    const JournalSegmentCatalogLimits& limits) {
    const auto bytes = encode(catalog, limits);
    if (!bytes) return std::nullopt;
    return digest(*bytes);
}

bool JournalSegmentCatalogFile::write(
    const std::string& path, const JournalSegmentCatalog& catalog,
    std::size_t retention_count,
    core::IPersistenceBoundaryObserver* boundary_observer,
    const JournalSegmentCatalogLimits& limits) {
    const auto bytes = JournalSegmentCatalogCodec::encode(catalog, limits);
    return bytes && publish(path, *bytes, retention_count, boundary_observer);
}

std::optional<JournalSegmentCatalog> JournalSegmentCatalogFile::restore(
    const std::string& path, const JournalSegmentCatalogLimits& limits) {
    auto identity = restore_identity(path, limits);
    if (!identity) return std::nullopt;
    return std::move(identity->catalog);
}

std::optional<JournalSegmentCatalogIdentity>
JournalSegmentCatalogFile::restore_identity(
    const std::string& path, const JournalSegmentCatalogLimits& limits) {
    if (path.empty()) return std::nullopt;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const auto size = input.tellg();
    if (size < 0 || static_cast<std::uint64_t>(size) >
                        limits.maximum_catalog_bytes) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!input) return std::nullopt;
    auto decoded = JournalSegmentCatalogCodec::decode(bytes, limits);
    if (!decoded) return std::nullopt;
    return JournalSegmentCatalogIdentity{
        std::move(*decoded.catalog), digest(bytes)};
}

}  // namespace core::journal
