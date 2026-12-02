#include "core/InterpretationDeliverySegmentRotation.h"

#include <cerrno>
#include <filesystem>
#include <limits>
#include <optional>
#include <utility>

#include "core/InterpretationDeliverySegmentAuthority.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation {
namespace {

bool valid_path(const std::string& path) noexcept {
    return !path.empty() && path.find('\0') == std::string::npos;
}

bool inject_failure(core::IPersistenceBoundaryObserver* observer,
                    core::PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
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

class GuardLease final {
public:
    GuardLease() = default;
    ~GuardLease() { release(); }

    GuardLease(const GuardLease&) = delete;
    GuardLease& operator=(const GuardLease&) = delete;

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

bool prepare_durable_empty_file(
    const std::string& path,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
#ifndef _WIN32
        if (inject_failure(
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
            !inject_failure(
                observer,
                core::PersistenceOperation::DeliverySuccessorSync) &&
            ::fsync(fd) == 0;
        if (synced && observer)
            observer->reached(
                core::PersistenceBoundary::DeliverySuccessorSynced);
        const bool close_failed = inject_failure(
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
            !inject_failure(
                observer,
                core::PersistenceOperation::DeliverySuccessorDirectorySync) &&
            ::fsync(directory_fd) == 0;
        const bool directory_close_failed = inject_failure(
            observer,
            core::PersistenceOperation::DeliverySuccessorDirectoryClose);
        const bool directory_closed = ::close(directory_fd) == 0;
        if (!directory_synced || directory_close_failed ||
            !directory_closed)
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

DeliverySegmentRotationResult failed(
    DeliverySegmentRotationStatus status,
    std::optional<DeliverySegmentCatalogIdentity> previous = std::nullopt,
    std::string successor_path = {}) noexcept {
    DeliverySegmentRotationResult result;
    result.status = status;
    result.previous_catalog = std::move(previous);
    result.successor_path = std::move(successor_path);
    return result;
}

}  // namespace

DeliverySegmentRotationResult InterpretationDeliverySegmentRotation::rotate(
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
            return failed(DeliverySegmentRotationStatus::InvalidConfiguration);
        }

        const std::string guard_path =
            delivery_base_path + InterpretationDeliverySegmentRotation::guard_suffix;
        const auto normalized_base = normalized_path(delivery_base_path);
        const auto normalized_catalog = normalized_path(catalog_path);
        const auto normalized_guard = normalized_path(guard_path);
        if (!normalized_base || !normalized_catalog || !normalized_guard ||
            *normalized_base == *normalized_catalog ||
            *normalized_catalog == *normalized_guard) {
            return failed(DeliverySegmentRotationStatus::InvalidConfiguration);
        }

        GuardLease guard;
        if (!guard.acquire(guard_path))
            return failed(
                DeliverySegmentRotationStatus::OwnershipUnavailable);

        auto authority =
            InterpretationDeliverySegmentAuthority::select_primary(
                delivery_base_path, catalog_path, limits);
        if (authority.status ==
            DeliverySegmentAuthorityStatus::CatalogRestoreFailed)
            return failed(
                DeliverySegmentRotationStatus::CatalogRestoreFailed);
        if (!authority) {
            return failed(DeliverySegmentRotationStatus::TopologyMismatch,
                          std::move(authority.catalog_identity));
        }
        auto previous = std::move(authority.catalog_identity);
        auto observed_active = std::move(authority.observed_active);

        const auto& current = previous->catalog;
        if (current.segments.empty() ||
            current.segments.back().state != DeliverySegmentState::Active) {
            return failed(DeliverySegmentRotationStatus::TopologyMismatch,
                          std::move(previous));
        }
        const auto& active = current.segments.back();
        if (observed_active->record_count == 0 ||
            observed_active->committed_bytes == 0) {
            return failed(DeliverySegmentRotationStatus::ActiveSegmentEmpty,
                          std::move(previous));
        }
        if (current.generation == std::numeric_limits<std::uint64_t>::max() ||
            active.segment_index ==
                SegmentedInterpretationDelivery::maximum_segment_index) {
            return failed(DeliverySegmentRotationStatus::GenerationExhausted,
                          std::move(previous));
        }
        if (current.segments.size() >= limits.delivery.maximum_segments) {
            return failed(DeliverySegmentRotationStatus::LimitExceeded,
                          std::move(previous));
        }

        const auto active_path = SegmentedInterpretationDelivery::segment_path(
            delivery_base_path, active.segment_index);
        const auto successor_path = SegmentedInterpretationDelivery::segment_path(
            delivery_base_path, active.segment_index + 1);
        if (!active_path || !successor_path) {
            return failed(DeliverySegmentRotationStatus::InvalidConfiguration,
                          std::move(previous));
        }
        const auto normalized_active = normalized_path(*active_path);
        const auto normalized_successor = normalized_path(*successor_path);
        if (!normalized_active || !normalized_successor ||
            *normalized_active == *normalized_catalog ||
            *normalized_active == *normalized_guard ||
            *normalized_successor == *normalized_catalog ||
            *normalized_successor == *normalized_guard ||
            *normalized_successor == *normalized_active) {
            return failed(DeliverySegmentRotationStatus::InvalidConfiguration,
                          std::move(previous), *successor_path);
        }

        auto proposed = current;
        proposed.segments.reserve(proposed.segments.size() + 1);
        auto& sealed = proposed.segments.back();
        sealed = *observed_active;
        sealed.state = DeliverySegmentState::Sealed;
        lob::utils::Sha256 empty_hash;
        DeliverySegmentDescriptor successor;
        successor.segment_index = sealed.segment_index + 1;
        successor.state = DeliverySegmentState::Active;
        successor.content_digest = empty_hash.finish();
        successor.previous_segment_digest = sealed.content_digest;
        proposed.segments.push_back(successor);
        ++proposed.generation;

        const auto proposed_digest =
            InterpretationDeliverySegmentCatalogCodec::artifact_digest(
                proposed, limits);
        if (!proposed_digest) {
            const auto validation =
                SegmentedInterpretationDelivery::validate_catalog(
                    proposed, limits.delivery);
            const auto status =
                validation == DeliverySegmentCatalogError::LimitExceeded
                    ? DeliverySegmentRotationStatus::LimitExceeded
                    : DeliverySegmentRotationStatus::TopologyMismatch;
            return failed(status, std::move(previous), *successor_path);
        }

        if (!prepare_durable_empty_file(*successor_path, observer)) {
            return failed(DeliverySegmentRotationStatus::SuccessorUnavailable,
                          std::move(previous), *successor_path);
        }
        const auto successor_inspection =
            SegmentedInterpretationDelivery::inspect(
                *successor_path, successor.segment_index,
                DeliverySegmentState::Active, sealed.content_digest,
                limits.delivery);
        if (successor_inspection.status != SegmentedDeliveryStatus::Complete ||
            !successor_inspection.descriptor ||
            *successor_inspection.descriptor != successor) {
            return failed(DeliverySegmentRotationStatus::SuccessorUnavailable,
                          std::move(previous), *successor_path);
        }

        if (!InterpretationDeliverySegmentCatalogFile::write(
                catalog_path, proposed, retention_count, observer, limits)) {
            return failed(DeliverySegmentRotationStatus::CatalogPublishFailed,
                          std::move(previous), *successor_path);
        }
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryRotationCatalogPublished);

        auto published =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                catalog_path, limits);
        if (!published || published->catalog != proposed ||
            published->artifact_digest != *proposed_digest) {
            return failed(
                DeliverySegmentRotationStatus::CatalogVerificationFailed,
                std::move(previous), *successor_path);
        }
        const auto final_verification =
            SegmentedInterpretationDelivery::verify(
                delivery_base_path, published->catalog, limits.delivery);
        if (final_verification.status != SegmentedDeliveryStatus::Complete ||
            final_verification.segments_verified !=
                published->catalog.segments.size()) {
            return failed(DeliverySegmentRotationStatus::FinalVerificationFailed,
                          std::move(previous), *successor_path);
        }
        if (observer)
            observer->reached(
                core::PersistenceBoundary::DeliveryRotationVerified);

        DeliverySegmentRotationResult result;
        result.status = DeliverySegmentRotationStatus::Rotated;
        result.previous_catalog = std::move(previous);
        result.published_catalog = std::move(published);
        result.successor_path = *successor_path;
        return result;
    } catch (...) {
        return failed(DeliverySegmentRotationStatus::FinalVerificationFailed);
    }
}

}  // namespace core::interpretation
