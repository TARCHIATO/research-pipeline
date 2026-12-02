#include "core/PersistenceManifest.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <vector>

#include "core/PortableBinary.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace core {
namespace {

constexpr std::array<std::uint8_t, 8> format1_magic{
    'L', 'O', 'B', 'M', 'N', 'F', '1', 0};
constexpr std::array<std::uint8_t, 8> format2_magic{
    'L', 'O', 'B', 'M', 'N', 'F', '2', 0};
constexpr std::uint8_t segmented_topology = 2;
constexpr std::uint8_t catalog_binding_flag = 1;

lob::utils::Sha256::Digest digest(
    std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

bool inject_failure(IPersistenceBoundaryObserver* observer,
                    PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

bool all_zero(const lob::utils::Sha256::Digest& value) noexcept {
    return std::all_of(value.begin(), value.end(),
                       [](std::uint8_t byte) { return byte == 0; });
}

bool valid(const PersistenceManifest& manifest) noexcept {
    if (manifest.snapshot_journal_sequence ==
            std::numeric_limits<std::uint64_t>::max() ||
        manifest.next_journal_sequence !=
            manifest.snapshot_journal_sequence + 1 ||
        manifest.journal_committed_bytes == 0) {
        return false;
    }
    if (!manifest.segment_catalog) return true;
    return !all_zero(manifest.snapshot_artifact_digest) &&
           !all_zero(manifest.journal_prefix_digest) &&
           !all_zero(manifest.segment_catalog->artifact_digest);
}

std::optional<std::vector<std::uint8_t>> encode(
    const PersistenceManifest& manifest) {
    if (!valid(manifest)) return std::nullopt;
    const bool segmented = manifest.segment_catalog.has_value();
    const std::size_t prefix_size =
        segmented ? PersistenceManifestFile::segmented_prefix_size
                  : PersistenceManifestFile::prefix_size;
    const std::size_t file_size =
        segmented ? PersistenceManifestFile::segmented_file_size
                  : PersistenceManifestFile::file_size;
    portable::BinaryWriter prefix(prefix_size);
    prefix.raw(segmented ? format2_magic : format1_magic);
    prefix.u32(segmented ? PersistenceManifestFile::segmented_format_version
                         : PersistenceManifestFile::format_version);
    prefix.u32(static_cast<std::uint32_t>(file_size));
    prefix.u64(manifest.snapshot_journal_sequence);
    prefix.u64(manifest.next_journal_sequence);
    prefix.u64(manifest.journal_committed_bytes);
    prefix.source_identity(manifest.source);
    constexpr std::array<std::uint8_t, 6> reserved{};
    prefix.raw(reserved);
    prefix.raw(manifest.snapshot_artifact_digest);
    prefix.raw(manifest.journal_prefix_digest);
    if (segmented) {
        prefix.u8(segmented_topology);
        prefix.u8(catalog_binding_flag);
        prefix.raw(reserved);
        prefix.u64(manifest.segment_catalog->generation);
        prefix.u64(manifest.segment_catalog->checkpoint_segment_id);
        prefix.raw(manifest.segment_catalog->artifact_digest);
    }
    if (prefix.bytes().size() != prefix_size) return std::nullopt;
    portable::BinaryWriter file(file_size);
    file.raw(prefix.bytes());
    file.raw(digest(prefix.bytes()));
    if (file.bytes().size() != file_size) return std::nullopt;
    return file.take();
}

#ifndef _WIN32
bool write_synced(const std::string& path,
                  std::span<const std::uint8_t> bytes,
                  IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(),
                          O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    if (inject_failure(observer,
                       PersistenceOperation::ManifestTemporaryWrite)) {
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
        observer->reached(PersistenceBoundary::ManifestTemporaryWritten);
    }
    const bool synced =
        !inject_failure(observer,
                        PersistenceOperation::ManifestTemporarySync) &&
        ::fsync(fd) == 0;
    if (synced && observer != nullptr) {
        observer->reached(PersistenceBoundary::ManifestTemporarySynced);
    }
    const bool close_failed = inject_failure(
        observer, PersistenceOperation::ManifestTemporaryClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer != nullptr) {
        observer->reached(PersistenceBoundary::ManifestTemporaryClosed);
    }
    return true;
}

bool sync_backup(const std::string& path,
                 IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    const bool synced =
        !inject_failure(observer, PersistenceOperation::ManifestBackupSync) &&
        ::fsync(fd) == 0;
    const bool close_failed =
        inject_failure(observer, PersistenceOperation::ManifestBackupClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer != nullptr) {
        observer->reached(PersistenceBoundary::ManifestBackupSynced);
    }
    return true;
}

bool sync_parent(const std::string& path,
                 IPersistenceBoundaryObserver* observer) noexcept {
    try {
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        const bool synced =
            !inject_failure(observer,
                            PersistenceOperation::ManifestDirectorySync) &&
            ::fsync(fd) == 0;
        const bool close_failed = inject_failure(
            observer, PersistenceOperation::ManifestDirectoryClose);
        const bool closed = ::close(fd) == 0;
        if (!synced || !closed || close_failed) return false;
        if (observer != nullptr) {
            observer->reached(PersistenceBoundary::ManifestDirectorySynced);
        }
        return true;
    } catch (...) {
        return false;
    }
}
#endif

bool publish(const std::string& path, std::span<const std::uint8_t> bytes,
             std::size_t retention_count,
             IPersistenceBoundaryObserver* observer) {
    if (retention_count == 0) return false;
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
        if (std::filesystem::exists(older, error)) {
            if (inject_failure(
                    observer,
                    PersistenceOperation::ManifestBackupRotationRename)) {
                return false;
            }
            std::filesystem::rename(older, newer, error);
            if (error) return false;
        }
        error.clear();
    }
    if (observer != nullptr) {
        observer->reached(PersistenceBoundary::ManifestBackupsRotated);
    }
    if (std::filesystem::exists(path, error)) {
        if (inject_failure(observer,
                           PersistenceOperation::ManifestPreviousCopy)) {
            return false;
        }
        std::filesystem::copy_file(
            path, path + ".bak.1",
            std::filesystem::copy_options::overwrite_existing, error);
        if (error) return false;
        if (observer != nullptr) {
            observer->reached(PersistenceBoundary::ManifestPreviousCopied);
        }
#ifndef _WIN32
        if (!sync_backup(path + ".bak.1", observer)) return false;
#endif
    }
    if (inject_failure(observer, PersistenceOperation::ManifestPublishRename)) {
        return false;
    }
    std::filesystem::rename(temporary, path, error);
    if (error) return false;
    if (observer != nullptr) {
        observer->reached(PersistenceBoundary::ManifestPublished);
    }
#ifndef _WIN32
    return sync_parent(path, observer);
#else
    return true;
#endif
}

}  // namespace

bool PersistenceManifestFile::write(
    const std::string& path, const PersistenceManifest& manifest,
    std::size_t retention_count,
    IPersistenceBoundaryObserver* boundary_observer) {
    const auto bytes = encode(manifest);
    return bytes && publish(path, *bytes, retention_count, boundary_observer);
}

std::optional<PersistenceManifest> PersistenceManifestFile::restore(
    const std::string& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const auto input_size = input.tellg();
    if (input_size != static_cast<std::streamoff>(file_size) &&
        input_size != static_cast<std::streamoff>(segmented_file_size)) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> file(static_cast<std::size_t>(input_size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(file.data()),
               static_cast<std::streamsize>(file.size()));
    if (!input) return std::nullopt;

    portable::BinaryReader header{
        std::span<const std::uint8_t>{file}.first(16)};
    std::array<std::uint8_t, 8> decoded_magic{};
    std::uint32_t version = 0;
    std::uint32_t size = 0;
    if (!header.raw(decoded_magic) || !header.u32(version) ||
        !header.u32(size) || !header.finish()) {
        return std::nullopt;
    }
    const bool segmented =
        decoded_magic == format2_magic && version == segmented_format_version &&
        size == segmented_file_size && file.size() == segmented_file_size;
    const bool single =
        decoded_magic == format1_magic && version == format_version &&
        size == file_size && file.size() == file_size;
    if (!single && !segmented) return std::nullopt;
    const std::size_t decoded_prefix_size =
        segmented ? segmented_prefix_size : prefix_size;
    lob::utils::Sha256::Digest stored_digest{};
    std::copy_n(file.data() + decoded_prefix_size, stored_digest.size(),
                stored_digest.data());
    if (digest(std::span<const std::uint8_t>{file}.first(decoded_prefix_size)) !=
            stored_digest) {
        return std::nullopt;
    }
    portable::BinaryReader reader{
        std::span<const std::uint8_t>{file}.first(decoded_prefix_size)};
    std::array<std::uint8_t, 8> repeated_magic{};
    std::array<std::uint8_t, 6> reserved{};
    std::uint32_t repeated_version = 0;
    std::uint32_t repeated_size = 0;
    PersistenceManifest manifest;
    if (!reader.raw(repeated_magic) || !reader.u32(repeated_version) ||
        !reader.u32(repeated_size) ||
        !reader.u64(manifest.snapshot_journal_sequence) ||
        !reader.u64(manifest.next_journal_sequence) ||
        !reader.u64(manifest.journal_committed_bytes) ||
        !reader.source_identity(manifest.source) || !reader.raw(reserved) ||
        !reader.raw(manifest.snapshot_artifact_digest) ||
        !reader.raw(manifest.journal_prefix_digest)) {
        return std::nullopt;
    }
    if (repeated_magic != decoded_magic || repeated_version != version ||
        repeated_size != size || reserved != std::array<std::uint8_t, 6>{}) {
        return std::nullopt;
    }
    if (segmented) {
        std::uint8_t topology = 0;
        std::uint8_t flags = 0;
        SegmentCatalogBinding binding;
        reserved = {};
        if (!reader.u8(topology) || !reader.u8(flags) ||
            !reader.raw(reserved) || !reader.u64(binding.generation) ||
            !reader.u64(binding.checkpoint_segment_id) ||
            !reader.raw(binding.artifact_digest) ||
            topology != segmented_topology || flags != catalog_binding_flag ||
            reserved != std::array<std::uint8_t, 6>{}) {
            return std::nullopt;
        }
        manifest.segment_catalog = binding;
    }
    if (!reader.finish() || !valid(manifest)) return std::nullopt;
    return manifest;
}

}  // namespace core
