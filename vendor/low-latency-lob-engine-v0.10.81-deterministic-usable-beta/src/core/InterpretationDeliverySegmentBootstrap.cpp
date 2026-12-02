#include "core/InterpretationDeliverySegmentBootstrap.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>

#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentRotation.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation {
namespace {

enum class FileState : std::uint8_t { Absent, Regular, Unsafe, IoError };

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

std::optional<std::filesystem::path> normalized_path(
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

FileState observe_file(const std::string& path) noexcept {
    try {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(path, error);
        if (error) {
            return error == std::errc::no_such_file_or_directory
                ? FileState::Absent : FileState::IoError;
        }
        if (!std::filesystem::exists(status)) return FileState::Absent;
        return std::filesystem::is_regular_file(status)
            ? FileState::Regular : FileState::Unsafe;
    } catch (...) {
        return FileState::IoError;
    }
}

class GuardLease final {
public:
    ~GuardLease() { release(); }

    GuardLease(const GuardLease&) = delete;
    GuardLease& operator=(const GuardLease&) = delete;
    GuardLease() = default;

    [[nodiscard]] bool acquire(const std::string& path) noexcept {
#ifndef _WIN32
        int flags = O_RDWR | O_CREAT | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        fd_ = ::open(path.c_str(), flags, 0600);
        struct stat metadata {};
        if (fd_ < 0 || ::fstat(fd_, &metadata) != 0 ||
            !S_ISREG(metadata.st_mode) || ::fchmod(fd_, 0600) != 0 ||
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

bool inject_failure(core::IPersistenceBoundaryObserver* observer,
                    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

bool prepare_empty_segment(
    const std::string& path,
    core::IPersistenceBoundaryObserver* observer) noexcept {
#ifndef _WIN32
    if (inject_failure(
            observer,
            core::PersistenceOperation::DeliveryBootstrapSegmentCreate))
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
            core::PersistenceBoundary::DeliveryBootstrapSegmentCreated);
    const bool synced =
        !inject_failure(
            observer,
            core::PersistenceOperation::DeliveryBootstrapSegmentSync) &&
        ::fsync(fd) == 0;
    if (synced && observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryBootstrapSegmentSynced);
    const bool close_failed = inject_failure(
        observer, core::PersistenceOperation::DeliveryBootstrapSegmentClose);
    (void)::flock(fd, LOCK_UN);
    const bool closed = ::close(fd) == 0;
    if (!synced || close_failed || !closed) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryBootstrapSegmentClosed);

    const auto parent = std::filesystem::path(path).parent_path();
    const std::string directory = parent.empty() ? "." : parent.string();
    const int directory_fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
    if (directory_fd < 0) return false;
    const bool directory_synced =
        !inject_failure(
            observer,
            core::PersistenceOperation::DeliveryBootstrapSegmentDirectorySync) &&
        ::fsync(directory_fd) == 0;
    const bool directory_close_failed = inject_failure(
        observer,
        core::PersistenceOperation::DeliveryBootstrapSegmentDirectoryClose);
    const bool directory_closed = ::close(directory_fd) == 0;
    if (!directory_synced || directory_close_failed || !directory_closed)
        return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::
                DeliveryBootstrapSegmentDirectorySynced);
    return true;
#else
    (void)path;
    (void)observer;
    return false;
#endif
}

bool canonical_topology_is_empty_or_segment_zero(
    const std::string& base_path) noexcept {
    try {
        const std::filesystem::path base(base_path);
        const auto parent = base.parent_path().empty()
            ? std::filesystem::path(".") : base.parent_path();
        const std::string prefix = base.filename().string() + ".segment.";
        std::error_code error;
        std::filesystem::directory_iterator iterator(parent, error);
        if (error) return false;
        bool observed_zero = false;
        for (const auto& entry : iterator) {
            const auto name = entry.path().filename().string();
            if (!name.starts_with(prefix)) continue;
            const std::string_view suffix(name.data() + prefix.size(),
                                          name.size() - prefix.size());
            if (suffix.size() != 12 ||
                !std::all_of(suffix.begin(), suffix.end(), [](char value) {
                    return value >= '0' && value <= '9';
                }) || suffix != "000000000000" || observed_zero)
                return false;
            const auto status = entry.symlink_status(error);
            if (error || !std::filesystem::is_regular_file(status) ||
                entry.file_size(error) != 0 || error)
                return false;
            observed_zero = true;
        }
        return true;
    } catch (...) {
        return false;
    }
}

DeliverySegmentBootstrapResult failure(
    DeliverySegmentBootstrapStatus status) noexcept {
    DeliverySegmentBootstrapResult result;
    result.status = status;
    return result;
}

DeliverySegmentBootstrapResult selected_result(
    DeliverySegmentBootstrapStatus status,
    DeliverySegmentAuthoritySelection selected) noexcept {
    DeliverySegmentBootstrapResult result;
    result.status = status;
    result.catalog_identity = std::move(selected.catalog_identity);
    result.active_path = std::move(selected.active_path);
    return result;
}

}  // namespace

DeliverySegmentBootstrapResult
InterpretationDeliverySegmentBootstrap::initialize(
    const std::string& delivery_base_path,
    const std::string& catalog_path,
    std::size_t retention_count,
    const DeliverySegmentCatalogCodecLimits& limits,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
        if (!valid_path(delivery_base_path) || !valid_path(catalog_path) ||
            retention_count < 2 ||
            retention_count >
                InterpretationDeliverySegmentCatalogFile::
                    maximum_retention_count ||
            limits.delivery.maximum_segments == 0) {
            return failure(
                DeliverySegmentBootstrapStatus::InvalidConfiguration);
        }
        const std::string guard_path = delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        const auto normalized_base = normalized_path(delivery_base_path);
        const auto normalized_catalog = normalized_path(catalog_path);
        const auto normalized_guard = normalized_path(guard_path);
        if (!normalized_base || !normalized_catalog || !normalized_guard ||
            *normalized_base == *normalized_catalog ||
            *normalized_base == *normalized_guard ||
            *normalized_catalog == *normalized_guard) {
            return failure(
                DeliverySegmentBootstrapStatus::InvalidConfiguration);
        }

        GuardLease guard;
        if (!guard.acquire(guard_path))
            return failure(
                DeliverySegmentBootstrapStatus::OwnershipUnavailable);

        const auto primary_state = observe_file(catalog_path);
        if (primary_state == FileState::Regular) {
            auto selected =
                InterpretationDeliverySegmentAuthority::select_primary(
                    delivery_base_path, catalog_path, limits);
            if (!selected)
                return failure(
                    DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
            return selected_result(
                DeliverySegmentBootstrapStatus::ExistingAuthority,
                std::move(selected));
        }
        if (primary_state != FileState::Absent)
            return failure(
                DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        for (std::size_t index = 1;
             index <=
                 InterpretationDeliverySegmentCatalogFile::
                     maximum_retention_count;
             ++index) {
            if (observe_file(catalog_path + ".bak." +
                             std::to_string(index)) != FileState::Absent)
                return failure(
                    DeliverySegmentBootstrapStatus::AmbiguousArtifacts);
        }
        const auto temporary_state = observe_file(catalog_path + ".tmp");
        if (temporary_state == FileState::Unsafe ||
            temporary_state == FileState::IoError ||
            !canonical_topology_is_empty_or_segment_zero(delivery_base_path))
            return failure(
                DeliverySegmentBootstrapStatus::AmbiguousArtifacts);

        const auto active_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path, 0);
        if (!active_path || !prepare_empty_segment(*active_path, observer))
            return failure(
                DeliverySegmentBootstrapStatus::SegmentUnavailable);
        const auto inspected = SegmentedInterpretationDelivery::inspect(
            *active_path, 0, DeliverySegmentState::Active, {},
            limits.delivery);
        if (inspected.status != SegmentedDeliveryStatus::Complete ||
            !inspected.descriptor || inspected.descriptor->record_count != 0 ||
            inspected.descriptor->committed_bytes != 0)
            return failure(
                DeliverySegmentBootstrapStatus::SegmentUnavailable);

        DeliverySegmentCatalog catalog{1, {*inspected.descriptor}};
        if (!InterpretationDeliverySegmentCatalogFile::write(
                catalog_path, catalog, retention_count, observer, limits))
            return failure(
                DeliverySegmentBootstrapStatus::CatalogPublishFailed);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryBootstrapCatalogPublished);
        auto selected = InterpretationDeliverySegmentAuthority::select_primary(
            delivery_base_path, catalog_path, limits);
        if (!selected || selected.catalog_identity->catalog != catalog ||
            selected.active_path != *active_path)
            return failure(
                DeliverySegmentBootstrapStatus::VerificationFailed);
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryBootstrapVerified);
        return selected_result(
            DeliverySegmentBootstrapStatus::Initialized,
            std::move(selected));
    } catch (...) {
        return failure(DeliverySegmentBootstrapStatus::VerificationFailed);
    }
}

}  // namespace core::interpretation
