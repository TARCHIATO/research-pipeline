#include "core/InterpretationDeliverySegmentCatalog.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

#include "core/PortableBinary.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation {
namespace {

using CatalogDecodeError = DeliverySegmentCatalogDecodeError;
using Digest = lob::utils::Sha256::Digest;

constexpr std::array<std::uint8_t, 8> magic{
    'L', 'O', 'B', 'D', 'S', 'E', 'G', '1'};
constexpr std::uint8_t has_records_flag = 1u << 0;
constexpr std::uint8_t starts_with_snapshot_flag = 1u << 1;
constexpr std::uint8_t known_flags =
    has_records_flag | starts_with_snapshot_flag;

Digest digest(std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

CatalogDecodeError map_error(DeliverySegmentCatalogError error) noexcept {
    switch (error) {
        case DeliverySegmentCatalogError::None:
            return CatalogDecodeError::None;
        case DeliverySegmentCatalogError::LimitExceeded:
            return CatalogDecodeError::LimitExceeded;
        case DeliverySegmentCatalogError::ContinuityViolation:
            return CatalogDecodeError::ContinuityViolation;
        case DeliverySegmentCatalogError::InvalidStructure:
            return CatalogDecodeError::InvalidStructure;
    }
    return CatalogDecodeError::InvalidStructure;
}

DeliverySegmentCatalogDecodeResult failure(CatalogDecodeError error) noexcept {
    return {std::nullopt, error};
}

std::optional<std::uint64_t> encoded_size(
    const DeliverySegmentCatalog& catalog,
    const DeliverySegmentCatalogCodecLimits& limits) noexcept {
    if (catalog.segments.size() > std::numeric_limits<std::uint32_t>::max() ||
        catalog.segments.size() > limits.delivery.maximum_segments)
        return std::nullopt;
    const auto count = static_cast<std::uint64_t>(catalog.segments.size());
    if (count >
        (std::numeric_limits<std::uint64_t>::max() -
         InterpretationDeliverySegmentCatalogCodec::header_size -
         InterpretationDeliverySegmentCatalogCodec::footer_size) /
            InterpretationDeliverySegmentCatalogCodec::descriptor_size)
        return std::nullopt;
    const auto bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        count * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    if (bytes > limits.maximum_catalog_bytes ||
        bytes > std::numeric_limits<std::size_t>::max())
        return std::nullopt;
    return bytes;
}

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

bool inject_failure(core::IPersistenceBoundaryObserver* observer,
                    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

#ifndef _WIN32
bool write_synced(
    const std::string& path, std::span<const std::uint8_t> bytes,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(),
                          O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (::fchmod(fd, 0600) != 0) {
        (void)::close(fd);
        return false;
    }
    if (inject_failure(
            observer,
            core::PersistenceOperation::DeliveryCatalogTemporaryWrite)) {
        (void)::close(fd);
        return false;
    }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto written =
            ::write(fd, bytes.data() + offset, bytes.size() - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            (void)::close(fd);
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogTemporaryWritten);
    const bool synced =
        !inject_failure(
            observer,
            core::PersistenceOperation::DeliveryCatalogTemporarySync) &&
        ::fsync(fd) == 0;
    if (synced && observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogTemporarySynced);
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::DeliveryCatalogTemporaryClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogTemporaryClosed);
    return true;
}

bool sync_backup(
    const std::string& path,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool synced =
        !inject_failure(
            observer,
            core::PersistenceOperation::DeliveryCatalogBackupSync) &&
        ::fsync(fd) == 0;
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::DeliveryCatalogBackupClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogBackupSynced);
    return true;
}

bool sync_parent(
    const std::string& path,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        const bool synced =
            !inject_failure(
                observer,
                core::PersistenceOperation::DeliveryCatalogDirectorySync) &&
            ::fsync(fd) == 0;
        const bool close_failed = inject_failure(
            observer,
            core::PersistenceOperation::DeliveryCatalogDirectoryClose);
        const bool closed = ::close(fd) == 0;
        if (!synced || !closed || close_failed) return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryCatalogDirectorySynced);
        return true;
    } catch (...) {
        return false;
    }
}
#endif

bool publish(
    const std::string& path, std::span<const std::uint8_t> bytes,
    std::size_t retention_count,
    core::IPersistenceBoundaryObserver* observer) {
    if (!valid_path(path) || retention_count == 0 ||
        retention_count >
            InterpretationDeliverySegmentCatalogFile::maximum_retention_count)
        return false;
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
                        DeliveryCatalogBackupRotationRename))
                return false;
            std::filesystem::rename(older, newer, error);
            if (error) return false;
        }
    }
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogBackupsRotated);

    const bool primary_exists = std::filesystem::exists(path, error);
    if (error) return false;
    if (primary_exists) {
        if (inject_failure(
                observer,
                core::PersistenceOperation::DeliveryCatalogPreviousCopy))
            return false;
        const auto backup = path + ".bak.1";
        std::filesystem::copy_file(
            path, backup, std::filesystem::copy_options::overwrite_existing,
            error);
        if (error) return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryCatalogPreviousCopied);
#ifndef _WIN32
        if (!sync_backup(backup, observer)) return false;
#endif
    }
    if (inject_failure(
            observer,
            core::PersistenceOperation::DeliveryCatalogPublishRename))
        return false;
    std::filesystem::rename(temporary, path, error);
    if (error) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryCatalogPublished);
#ifndef _WIN32
    return sync_parent(path, observer);
#else
    return true;
#endif
}

}  // namespace

std::size_t
InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
    const DeliverySegmentCatalogCodecLimits& limits) noexcept {
    constexpr auto fixed_bytes = header_size + footer_size;
    if (limits.maximum_catalog_bytes < fixed_bytes + descriptor_size)
        return 0;
    const auto byte_capacity = static_cast<std::uint64_t>(
        (limits.maximum_catalog_bytes - fixed_bytes) / descriptor_size);
    return static_cast<std::size_t>(std::min<std::uint64_t>({
        byte_capacity,
        static_cast<std::uint64_t>(limits.delivery.maximum_segments),
        std::numeric_limits<std::uint32_t>::max(),
        std::numeric_limits<std::size_t>::max(),
    }));
}

std::optional<std::vector<std::uint8_t>>
InterpretationDeliverySegmentCatalogCodec::encode(
    const DeliverySegmentCatalog& catalog,
    const DeliverySegmentCatalogCodecLimits& limits) {
    if (SegmentedInterpretationDelivery::validate_catalog(
            catalog, limits.delivery) != DeliverySegmentCatalogError::None)
        return std::nullopt;
    const auto total_bytes = encoded_size(catalog, limits);
    if (!total_bytes) return std::nullopt;

    portable::BinaryWriter writer(static_cast<std::size_t>(*total_bytes));
    writer.raw(magic);
    writer.u32(format_version);
    writer.u32(header_size);
    writer.u64(*total_bytes);
    writer.u64(catalog.generation);
    writer.u32(static_cast<std::uint32_t>(catalog.segments.size()));
    writer.u32(descriptor_size);
    constexpr std::array<std::uint8_t, 8> header_reserved{};
    writer.raw(header_reserved);

    for (const auto& segment : catalog.segments) {
        writer.u64(segment.segment_index);
        writer.u8(static_cast<std::uint8_t>(segment.state));
        std::uint8_t flags = segment.record_count == 0 ? 0 : has_records_flag;
        if (segment.starts_with_snapshot)
            flags |= starts_with_snapshot_flag;
        writer.u8(flags);
        constexpr std::array<std::uint8_t, 6> prefix_reserved{};
        writer.raw(prefix_reserved);
        writer.u64(segment.committed_bytes);
        writer.u64(segment.record_count);
        writer.u64(segment.transaction_count);
        writer.u64(segment.first_kinetic_sequence.value_or(0));
        writer.u64(segment.last_kinetic_sequence.value_or(0));
        writer.source_identity(
            segment.first_source.value_or(lob::domain::SourceIdentity{}));
        writer.source_identity(
            segment.last_source.value_or(lob::domain::SourceIdentity{}));
        constexpr std::array<std::uint8_t, 4> suffix_reserved{};
        writer.raw(suffix_reserved);
        writer.raw(segment.content_digest);
        writer.raw(segment.previous_segment_digest);
    }
    if (writer.bytes().size() != *total_bytes - footer_size)
        return std::nullopt;
    writer.raw(digest(writer.bytes()));
    if (writer.bytes().size() != *total_bytes) return std::nullopt;
    return writer.take();
}

DeliverySegmentCatalogDecodeResult
InterpretationDeliverySegmentCatalogCodec::decode(
    std::span<const std::uint8_t> bytes,
    const DeliverySegmentCatalogCodecLimits& limits) noexcept {
    try {
        if (bytes.size() < header_size)
            return failure(CatalogDecodeError::Truncated);
        portable::BinaryReader header{bytes.first(header_size)};
        std::array<std::uint8_t, 8> decoded_magic{};
        std::array<std::uint8_t, 8> header_reserved{};
        std::uint32_t version = 0;
        std::uint32_t decoded_header_size = 0;
        std::uint32_t count = 0;
        std::uint32_t decoded_descriptor_size = 0;
        std::uint64_t total_bytes = 0;
        DeliverySegmentCatalog catalog;
        if (!header.raw(decoded_magic) || !header.u32(version) ||
            !header.u32(decoded_header_size) || !header.u64(total_bytes) ||
            !header.u64(catalog.generation) || !header.u32(count) ||
            !header.u32(decoded_descriptor_size) ||
            !header.raw(header_reserved) || !header.finish())
            return failure(CatalogDecodeError::Truncated);
        if (decoded_magic != magic || version != format_version)
            return failure(CatalogDecodeError::UnsupportedFormat);
        if (decoded_header_size != header_size ||
            decoded_descriptor_size != descriptor_size || count == 0 ||
            header_reserved != std::array<std::uint8_t, 8>{})
            return failure(CatalogDecodeError::InvalidStructure);
        if (count > limits.delivery.maximum_segments ||
            total_bytes > limits.maximum_catalog_bytes)
            return failure(CatalogDecodeError::LimitExceeded);
        const auto expected =
            static_cast<std::uint64_t>(header_size) +
            static_cast<std::uint64_t>(count) * descriptor_size + footer_size;
        if (total_bytes != expected)
            return failure(CatalogDecodeError::InvalidStructure);
        if (bytes.size() < total_bytes)
            return failure(CatalogDecodeError::Truncated);
        if (bytes.size() > total_bytes)
            return failure(CatalogDecodeError::TrailingBytes);

        Digest stored_digest{};
        for (std::size_t index = 0; index < stored_digest.size(); ++index)
            stored_digest[index] = bytes[bytes.size() - footer_size + index];
        if (stored_digest != digest(bytes.first(bytes.size() - footer_size)))
            return failure(CatalogDecodeError::DigestMismatch);

        portable::BinaryReader records{bytes.subspan(
            header_size, bytes.size() - header_size - footer_size)};
        catalog.segments.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index) {
            DeliverySegmentDescriptor segment;
            std::uint8_t state = 0;
            std::uint8_t flags = 0;
            std::array<std::uint8_t, 6> prefix_reserved{};
            std::array<std::uint8_t, 4> suffix_reserved{};
            std::uint64_t first_sequence = 0;
            std::uint64_t last_sequence = 0;
            lob::domain::SourceIdentity first_source{};
            lob::domain::SourceIdentity last_source{};
            if (!records.u64(segment.segment_index) || !records.u8(state) ||
                !records.u8(flags) || !records.raw(prefix_reserved) ||
                !records.u64(segment.committed_bytes) ||
                !records.u64(segment.record_count) ||
                !records.u64(segment.transaction_count) ||
                !records.u64(first_sequence) ||
                !records.u64(last_sequence) ||
                !records.source_identity(first_source) ||
                !records.source_identity(last_source) ||
                !records.raw(suffix_reserved) ||
                !records.raw(segment.content_digest) ||
                !records.raw(segment.previous_segment_digest))
                return failure(CatalogDecodeError::Truncated);
            if ((flags & ~known_flags) != 0 ||
                prefix_reserved != std::array<std::uint8_t, 6>{} ||
                suffix_reserved != std::array<std::uint8_t, 4>{})
                return failure(CatalogDecodeError::InvalidStructure);
            segment.state = static_cast<DeliverySegmentState>(state);
            segment.starts_with_snapshot =
                (flags & starts_with_snapshot_flag) != 0;
            if ((flags & has_records_flag) != 0) {
                segment.first_kinetic_sequence = first_sequence;
                segment.last_kinetic_sequence = last_sequence;
                segment.first_source = first_source;
                segment.last_source = last_source;
            } else if (first_sequence != 0 || last_sequence != 0 ||
                       first_source != lob::domain::SourceIdentity{} ||
                       last_source != lob::domain::SourceIdentity{}) {
                return failure(CatalogDecodeError::InvalidStructure);
            }
            catalog.segments.push_back(std::move(segment));
        }
        if (!records.finish())
            return failure(CatalogDecodeError::InvalidStructure);
        const auto validated =
            SegmentedInterpretationDelivery::validate_catalog(
                catalog, limits.delivery);
        if (validated != DeliverySegmentCatalogError::None)
            return failure(map_error(validated));
        return {std::move(catalog), CatalogDecodeError::None};
    } catch (const std::bad_alloc&) {
        return failure(CatalogDecodeError::LimitExceeded);
    } catch (const std::length_error&) {
        return failure(CatalogDecodeError::LimitExceeded);
    }
}

std::optional<Digest>
InterpretationDeliverySegmentCatalogCodec::artifact_digest(
    const DeliverySegmentCatalog& catalog,
    const DeliverySegmentCatalogCodecLimits& limits) {
    const auto bytes = encode(catalog, limits);
    if (!bytes) return std::nullopt;
    return digest(*bytes);
}

bool InterpretationDeliverySegmentCatalogFile::write(
    const std::string& path, const DeliverySegmentCatalog& catalog,
    std::size_t retention_count,
    core::IPersistenceBoundaryObserver* boundary_observer,
    const DeliverySegmentCatalogCodecLimits& limits) {
    const auto bytes =
        InterpretationDeliverySegmentCatalogCodec::encode(catalog, limits);
    return bytes && publish(
        path, *bytes, retention_count, boundary_observer);
}

std::optional<DeliverySegmentCatalog>
InterpretationDeliverySegmentCatalogFile::restore(
    const std::string& path,
    const DeliverySegmentCatalogCodecLimits& limits) {
    auto identity = restore_identity(path, limits);
    if (!identity) return std::nullopt;
    return std::move(identity->catalog);
}

std::optional<DeliverySegmentCatalogIdentity>
InterpretationDeliverySegmentCatalogFile::restore_identity(
    const std::string& path,
    const DeliverySegmentCatalogCodecLimits& limits) {
    if (!valid_path(path)) return std::nullopt;
    std::error_code error;
    const auto filesystem_path = std::filesystem::path(path);
    if (!std::filesystem::is_regular_file(filesystem_path, error) || error)
        return std::nullopt;
    const auto size = std::filesystem::file_size(filesystem_path, error);
    if (error || size > limits.maximum_catalog_bytes ||
        size > std::numeric_limits<std::size_t>::max())
        return std::nullopt;

    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    if (!input || input.peek() != std::ifstream::traits_type::eof())
        return std::nullopt;
    auto decoded =
        InterpretationDeliverySegmentCatalogCodec::decode(bytes, limits);
    if (!decoded) return std::nullopt;
    return DeliverySegmentCatalogIdentity{
        std::move(*decoded.catalog), digest(bytes)};
}

}  // namespace core::interpretation
