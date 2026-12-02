#include "core/InterpretationDeliveryCatalogChainFile.h"

#include <array>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation {
namespace {

using Digest = lob::utils::Sha256::Digest;

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

Digest digest(std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

bool inject_failure(
    core::IPersistenceBoundaryObserver* observer,
    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

#ifndef _WIN32
bool write_synced(
    const std::string& path, std::span<const std::uint8_t> bytes,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    const int fd = ::open(
        path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (::fchmod(fd, 0600) != 0) {
        (void)::close(fd);
        return false;
    }
    if (inject_failure(
            observer,
            core::PersistenceOperation::DeliveryChainTemporaryWrite)) {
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
            core::PersistenceBoundary::DeliveryChainTemporaryWritten);
    const bool synced =
        !inject_failure(
            observer,
            core::PersistenceOperation::DeliveryChainTemporarySync) &&
        ::fsync(fd) == 0;
    if (synced && observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryChainTemporarySynced);
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::DeliveryChainTemporaryClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryChainTemporaryClosed);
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
            core::PersistenceOperation::DeliveryChainBackupSync) &&
        ::fsync(fd) == 0;
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::DeliveryChainBackupClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryChainBackupSynced);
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
                core::PersistenceOperation::DeliveryChainDirectorySync) &&
            ::fsync(fd) == 0;
        const bool close_failed = inject_failure(
            observer,
            core::PersistenceOperation::DeliveryChainDirectoryClose);
        const bool closed = ::close(fd) == 0;
        if (!synced || !closed || close_failed) return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainDirectorySynced);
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
            InterpretationDeliveryCatalogChainFile::maximum_retention_count)
        return false;
    const std::string temporary = path + ".tmp";
#ifndef _WIN32
    if (!write_synced(temporary, bytes, observer)) return false;
#else
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(bytes.data()),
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
                        DeliveryChainBackupRotationRename))
                return false;
            std::filesystem::rename(older, newer, error);
            if (error) return false;
        }
    }
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryChainBackupsRotated);

    const bool primary_exists = std::filesystem::exists(path, error);
    if (error) return false;
    if (primary_exists) {
        if (inject_failure(
                observer,
                core::PersistenceOperation::DeliveryChainPreviousCopy))
            return false;
        const auto backup = path + ".bak.1";
        std::filesystem::copy_file(
            path, backup, std::filesystem::copy_options::overwrite_existing,
            error);
        if (error) return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryChainPreviousCopied);
#ifndef _WIN32
        if (!sync_backup(backup, observer)) return false;
#endif
    }
    if (inject_failure(
            observer,
            core::PersistenceOperation::DeliveryChainPublishRename))
        return false;
    std::filesystem::rename(temporary, path, error);
    if (error) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryChainPublished);
#ifndef _WIN32
    return sync_parent(path, observer);
#else
    return true;
#endif
}

}  // namespace

bool InterpretationDeliveryCatalogChainFile::write(
    const std::string& path, const DeliveryCatalogChain& chain,
    std::size_t retention_count,
    core::IPersistenceBoundaryObserver* boundary_observer,
    const DeliveryCatalogChainLimits& limits) {
    const auto bytes =
        InterpretationDeliveryCatalogChainCodec::encode(chain, limits);
    return bytes &&
           publish(path, *bytes, retention_count, boundary_observer);
}

std::optional<DeliveryCatalogChain>
InterpretationDeliveryCatalogChainFile::restore(
    const std::string& path,
    const DeliveryCatalogChainLimits& limits) {
    auto identity = restore_identity(path, limits);
    if (!identity) return std::nullopt;
    return std::move(identity->chain);
}

std::optional<DeliveryCatalogChainIdentity>
InterpretationDeliveryCatalogChainFile::restore_identity(
    const std::string& path,
    const DeliveryCatalogChainLimits& limits) {
    if (!valid_path(path)) return std::nullopt;
    std::error_code error;
    const auto filesystem_path = std::filesystem::path(path);
    if (!std::filesystem::is_regular_file(filesystem_path, error) || error)
        return std::nullopt;
    const auto size = std::filesystem::file_size(filesystem_path, error);
    if (error || size > limits.maximum_chain_bytes ||
        size > std::numeric_limits<std::size_t>::max())
        return std::nullopt;

    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.read(
        reinterpret_cast<char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    if (!input || input.peek() != std::ifstream::traits_type::eof())
        return std::nullopt;
    auto decoded = InterpretationDeliveryCatalogChainCodec::decode(
        bytes, limits);
    if (!decoded) return std::nullopt;
    return DeliveryCatalogChainIdentity{
        std::move(*decoded.chain), digest(bytes)};
}

}  // namespace core::interpretation
