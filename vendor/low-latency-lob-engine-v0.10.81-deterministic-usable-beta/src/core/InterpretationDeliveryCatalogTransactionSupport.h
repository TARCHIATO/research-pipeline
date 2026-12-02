#ifndef CORE_INTERPRETATION_DELIVERY_CATALOG_TRANSACTION_SUPPORT_H
#define CORE_INTERPRETATION_DELIVERY_CATALOG_TRANSACTION_SUPPORT_H

#include <cerrno>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/InterpretationDeliverySegmentCatalog.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation::detail {

inline bool valid_transaction_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

inline bool inject_transaction_failure(
    core::IPersistenceBoundaryObserver* observer,
    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

inline std::optional<std::filesystem::path> normalized_transaction_path(
    const std::string& path) noexcept {
    try {
        std::error_code error;
        auto result = std::filesystem::weakly_canonical(path, error);
        if (error) {
            error.clear();
            result = std::filesystem::absolute(path, error).lexically_normal();
        }
        if (error || result.empty()) return std::nullopt;
        return result;
    } catch (...) {
        return std::nullopt;
    }
}

class DeliveryCatalogGuardLease final {
public:
    DeliveryCatalogGuardLease() = default;
    ~DeliveryCatalogGuardLease() { release(); }
    DeliveryCatalogGuardLease(const DeliveryCatalogGuardLease&) = delete;
    DeliveryCatalogGuardLease& operator=(
        const DeliveryCatalogGuardLease&) = delete;

    [[nodiscard]] bool acquire(const std::string& path) noexcept {
#ifndef _WIN32
        int flags = O_RDWR | O_CREAT | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        fd_ = ::open(path.c_str(), flags, 0600);
        if (fd_ < 0) return false;
        struct stat metadata {};
        if (::fstat(fd_, &metadata) != 0 || !S_ISREG(metadata.st_mode) ||
            ::fchmod(fd_, 0600) != 0 ||
            ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
            release();
            return false;
        }
        locked_ = true;
        return true;
#else
        (void)path;
        return false;
#endif
    }

private:
    void release() noexcept {
#ifndef _WIN32
        if (fd_ >= 0) {
            if (locked_) (void)::flock(fd_, LOCK_UN);
            (void)::close(fd_);
        }
#endif
        fd_ = -1;
        locked_ = false;
    }

    int fd_ = -1;
    bool locked_ = false;
};

inline bool prepare_durable_empty_delivery_file(
    const std::string& path,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
#ifndef _WIN32
        if (inject_transaction_failure(
                observer,
                core::PersistenceOperation::DeliverySuccessorCreate))
            return false;
        int flags = O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        int fd = ::open(path.c_str(), flags, 0600);
        if (fd < 0 && errno == EEXIST) {
            flags &= ~(O_CREAT | O_EXCL);
            fd = ::open(path.c_str(), flags);
        }
        struct stat metadata {};
        if (fd < 0 || ::fstat(fd, &metadata) != 0 ||
            !S_ISREG(metadata.st_mode) || metadata.st_size != 0 ||
            ::fchmod(fd, 0600) != 0 ||
            ::flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (fd >= 0) (void)::close(fd);
            return false;
        }
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliverySuccessorCreated);
        const bool synced =
            !inject_transaction_failure(
                observer,
                core::PersistenceOperation::DeliverySuccessorSync) &&
            ::fsync(fd) == 0;
        if (synced && observer)
            observer->reached(
                core::PersistenceBoundary::DeliverySuccessorSynced);
        const bool close_failed = inject_transaction_failure(
            observer, core::PersistenceOperation::DeliverySuccessorClose);
        (void)::flock(fd, LOCK_UN);
        const bool closed = ::close(fd) == 0;
        if (!synced || close_failed || !closed) return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliverySuccessorClosed);
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int directory_fd =
            ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (directory_fd < 0) return false;
        const bool directory_synced =
            !inject_transaction_failure(
                observer,
                core::PersistenceOperation::DeliverySuccessorDirectorySync) &&
            ::fsync(directory_fd) == 0;
        const bool directory_close_failed = inject_transaction_failure(
            observer,
            core::PersistenceOperation::DeliverySuccessorDirectoryClose);
        const bool directory_closed = ::close(directory_fd) == 0;
        if (!directory_synced || directory_close_failed || !directory_closed)
            return false;
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliverySuccessorDirectorySynced);
        return true;
#else
        (void)path;
        (void)observer;
        return false;
#endif
    } catch (...) {
        return false;
    }
}

enum class CatalogArtifactPreparation : std::uint8_t {
    Ready,
    Conflict,
    Failed,
};

inline CatalogArtifactPreparation prepare_catalog_artifact(
    const std::string& path,
    const DeliverySegmentCatalogIdentity& expected,
    const DeliverySegmentCatalogCodecLimits& limits,
    core::IPersistenceBoundaryObserver* observer) {
    std::error_code error;
    if (std::filesystem::exists(path, error)) {
        if (error) return CatalogArtifactPreparation::Failed;
        const auto existing =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                path, limits);
        return existing == expected ? CatalogArtifactPreparation::Ready
                                    : CatalogArtifactPreparation::Conflict;
    }
    if (error) return CatalogArtifactPreparation::Failed;
    if (!InterpretationDeliverySegmentCatalogFile::write(
            path, expected.catalog, 1, observer, limits))
        return CatalogArtifactPreparation::Failed;
    const auto published =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path, limits);
    return published == expected ? CatalogArtifactPreparation::Ready
                                 : CatalogArtifactPreparation::Failed;
}

inline bool distinct_transaction_paths(
    const std::vector<std::string>& paths) noexcept {
    try {
        std::set<std::filesystem::path> normalized;
        for (const auto& path : paths) {
            const auto value = normalized_transaction_path(path);
            if (!value || !normalized.insert(*value).second) return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace core::interpretation::detail

#endif
