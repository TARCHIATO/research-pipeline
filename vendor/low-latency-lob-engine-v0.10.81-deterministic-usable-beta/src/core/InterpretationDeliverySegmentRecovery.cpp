#include "core/InterpretationDeliverySegmentRecovery.h"

#include <filesystem>
#include <optional>
#include <utility>

#include "core/InterpretationDeliverySegmentRotation.h"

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

DeliverySegmentRecoveryResult failure(
    DeliverySegmentRecoveryStatus status) noexcept {
    DeliverySegmentRecoveryResult result;
    result.status = status;
    return result;
}

bool sealed_topology_matches(
    const std::string& base_path,
    const DeliverySegmentCatalog& catalog,
    const SegmentedDeliveryLimits& limits) noexcept {
    try {
        if (catalog.segments.empty() ||
            catalog.segments.back().state != DeliverySegmentState::Active)
            return false;
        for (std::size_t index = 0; index + 1 < catalog.segments.size();
             ++index) {
            const auto& expected = catalog.segments[index];
            if (expected.state != DeliverySegmentState::Sealed) return false;
            const auto path = SegmentedInterpretationDelivery::segment_path(
                base_path, expected.segment_index);
            if (!path) return false;
            const auto inspected = SegmentedInterpretationDelivery::inspect(
                *path, expected.segment_index, expected.state,
                expected.previous_segment_digest, limits);
            if (inspected.status != SegmentedDeliveryStatus::Complete ||
                !inspected.descriptor ||
                *inspected.descriptor != expected)
                return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

DeliverySegmentRecoveryResult
InterpretationDeliverySegmentRecovery::recover_primary(
    const std::string& delivery_base_path,
    const std::string& catalog_path,
    const DeliverySegmentCatalogCodecLimits& limits) noexcept {
    try {
        if (!valid_path(delivery_base_path) || !valid_path(catalog_path) ||
            limits.delivery.maximum_segments == 0)
            return failure(
                DeliverySegmentRecoveryStatus::InvalidConfiguration);
        const std::string guard_path = delivery_base_path +
            InterpretationDeliverySegmentRotation::guard_suffix;
        const auto normalized_base = normalized_path(delivery_base_path);
        const auto normalized_catalog = normalized_path(catalog_path);
        const auto normalized_guard = normalized_path(guard_path);
        if (!normalized_base || !normalized_catalog || !normalized_guard ||
            *normalized_base == *normalized_catalog ||
            *normalized_base == *normalized_guard ||
            *normalized_catalog == *normalized_guard)
            return failure(
                DeliverySegmentRecoveryStatus::InvalidConfiguration);

        GuardLease guard;
        if (!guard.acquire(guard_path))
            return failure(
                DeliverySegmentRecoveryStatus::OwnershipUnavailable);
        const auto identity =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                catalog_path, limits);
        if (!identity)
            return failure(
                DeliverySegmentRecoveryStatus::CatalogRestoreFailed);
        if (!sealed_topology_matches(
                delivery_base_path, identity->catalog, limits.delivery))
            return failure(
                DeliverySegmentRecoveryStatus::SealedTopologyMismatch);

        const auto& active = identity->catalog.segments.back();
        const auto active_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path, active.segment_index);
        if (!active_path)
            return failure(
                DeliverySegmentRecoveryStatus::InvalidConfiguration);
        bool repaired = false;
        {
            InterpretationDeliveryFileWriter writer(
                *active_path, limits.delivery.file,
                DeliveryFileSyncMode::Full, true, nullptr, false);
            if (!writer.is_open())
                return failure(
                    DeliverySegmentRecoveryStatus::ActiveRecoveryFailed);
            repaired = writer.recovered_incomplete_tail();
        }

        auto selected =
            InterpretationDeliverySegmentAuthority::select_primary(
                delivery_base_path, catalog_path, limits);
        if (!selected || selected.catalog_identity != identity ||
            selected.active_path != *active_path)
            return failure(
                DeliverySegmentRecoveryStatus::FinalVerificationFailed);
        DeliverySegmentRecoveryResult result;
        result.status = repaired
            ? DeliverySegmentRecoveryStatus::RepairedAndSelected
            : DeliverySegmentRecoveryStatus::Selected;
        result.selection = std::move(selected);
        return result;
    } catch (...) {
        return failure(
            DeliverySegmentRecoveryStatus::FinalVerificationFailed);
    }
}

}  // namespace core::interpretation
