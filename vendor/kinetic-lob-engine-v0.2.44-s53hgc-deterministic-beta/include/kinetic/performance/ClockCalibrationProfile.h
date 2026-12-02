#pragma once

#include "kinetic/performance/ClockDomain.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

namespace kinetic::performance {

inline constexpr std::uint32_t kClockProfileMagic = 0x4B434C50U;
inline constexpr std::uint16_t kClockProfileVersion = 1U;
inline constexpr std::uint16_t kClockProfileBytes = 128U;

struct alignas(64) ClockCalibrationProfile final {
    std::uint32_t magic{kClockProfileMagic};
    std::uint16_t version{kClockProfileVersion};
    std::uint16_t size_bytes{kClockProfileBytes};
    ClockDomainId producer_domain{ClockDomainId::Unknown};
    ClockDomainId consumer_domain{ClockDomainId::Unknown};
    std::uint16_t reserved_header{};
    std::uint64_t samples{};
    std::uint64_t minimum_samples{};
    std::int64_t offset_ns{};
    std::uint64_t jitter_ns{};
    std::uint64_t max_abs_offset_ns{};
    std::uint64_t max_jitter_ns{};
    std::uint64_t calibrated_at_ns{};
    std::uint64_t expires_at_ns{};
    std::uint32_t checksum{};
    std::uint32_t reserved_checksum{};
    std::array<std::byte, 40U> reserved{};
};

static_assert(sizeof(ClockCalibrationProfile) == 128U);
static_assert(alignof(ClockCalibrationProfile) == 64U);
static_assert(offsetof(ClockCalibrationProfile, offset_ns) == 32U);
static_assert(offsetof(ClockCalibrationProfile, checksum) == 80U);

enum class ClockProfileStatus : std::uint8_t {
    Valid = 0,
    InvalidCalibration = 1,
    InvalidMagic = 2,
    InvalidVersion = 3,
    InvalidSize = 4,
    InvalidDomain = 5,
    InvalidBounds = 6,
    ChecksumMismatch = 7,
    Expired = 8,
    DomainMismatch = 9,
    ContractMismatch = 10,
};

struct ClockProfileBuildResult final {
    ClockProfileStatus status{ClockProfileStatus::InvalidCalibration};
    ClockCalibrationProfile profile{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockProfileStatus::Valid;
    }
};

struct ClockProfileLoadResult final {
    ClockProfileStatus status{ClockProfileStatus::InvalidCalibration};
    ClockCalibrationResult calibration{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockProfileStatus::Valid;
    }
};

[[nodiscard]] inline bool isKnownClockDomain(
    const ClockDomainId domain) noexcept {
    return domain != ClockDomainId::Unknown &&
           domain <= ClockDomainId::Wall;
}

[[nodiscard]] inline std::uint32_t checksumClockProfile(
    const ClockCalibrationProfile& profile) noexcept {
    std::uint32_t hash = 2166136261U;
    const auto mix = [&hash](const auto& value) noexcept {
        using Value = std::remove_cvref_t<decltype(value)>;
        for (const std::byte byte : std::as_bytes(std::span<const Value>(&value, 1U))) {
            hash ^= std::to_integer<std::uint8_t>(byte);
            hash *= 16777619U;
        }
    };
    mix(profile.magic);
    mix(profile.version);
    mix(profile.size_bytes);
    mix(profile.producer_domain);
    mix(profile.consumer_domain);
    mix(profile.reserved_header);
    mix(profile.samples);
    mix(profile.minimum_samples);
    mix(profile.offset_ns);
    mix(profile.jitter_ns);
    mix(profile.max_abs_offset_ns);
    mix(profile.max_jitter_ns);
    mix(profile.calibrated_at_ns);
    mix(profile.expires_at_ns);
    mix(profile.reserved_checksum);
    for (const std::byte byte : profile.reserved) {
        hash ^= std::to_integer<std::uint8_t>(byte);
        hash *= 16777619U;
    }
    return hash;
}

[[nodiscard]] inline ClockProfileBuildResult makeClockCalibrationProfile(
    const ClockCalibrationContract& contract,
    const ClockCalibrationResult& calibration,
    const std::uint64_t calibrated_at_ns,
    const std::uint64_t expires_at_ns) noexcept {
    ClockProfileBuildResult result{};
    if (!calibration.valid()) {
        return result;
    }
    if (!isKnownClockDomain(contract.producer_domain) ||
        !isKnownClockDomain(contract.consumer_domain) ||
        calibration.samples < contract.minimum_samples ||
        signedMagnitude(calibration.offset_ns) > contract.max_abs_offset_ns ||
        calibration.jitter_ns > contract.max_jitter_ns) {
        result.status = ClockProfileStatus::InvalidBounds;
        return result;
    }
    result.profile.producer_domain = contract.producer_domain;
    result.profile.consumer_domain = contract.consumer_domain;
    result.profile.samples = calibration.samples;
    result.profile.minimum_samples = contract.minimum_samples;
    result.profile.offset_ns = calibration.offset_ns;
    result.profile.jitter_ns = calibration.jitter_ns;
    result.profile.max_abs_offset_ns = contract.max_abs_offset_ns;
    result.profile.max_jitter_ns = contract.max_jitter_ns;
    result.profile.calibrated_at_ns = calibrated_at_ns;
    result.profile.expires_at_ns = expires_at_ns;
    result.profile.checksum = checksumClockProfile(result.profile);
    result.status = ClockProfileStatus::Valid;
    return result;
}

[[nodiscard]] inline ClockProfileStatus validateClockProfile(
    const ClockCalibrationProfile& profile,
    const std::uint64_t now_ns) noexcept {
    if (profile.magic != kClockProfileMagic) {
        return ClockProfileStatus::InvalidMagic;
    }
    if (profile.version != kClockProfileVersion) {
        return ClockProfileStatus::InvalidVersion;
    }
    if (profile.size_bytes != kClockProfileBytes ||
        sizeof(profile) != kClockProfileBytes) {
        return ClockProfileStatus::InvalidSize;
    }
    if (!isKnownClockDomain(profile.producer_domain) ||
        !isKnownClockDomain(profile.consumer_domain)) {
        return ClockProfileStatus::InvalidDomain;
    }
    if (profile.samples < profile.minimum_samples ||
        signedMagnitude(profile.offset_ns) > profile.max_abs_offset_ns ||
        profile.jitter_ns > profile.max_jitter_ns) {
        return ClockProfileStatus::InvalidBounds;
    }
    if (profile.checksum != checksumClockProfile(profile)) {
        return ClockProfileStatus::ChecksumMismatch;
    }
    if (profile.expires_at_ns != 0U && now_ns > profile.expires_at_ns) {
        return ClockProfileStatus::Expired;
    }
    return ClockProfileStatus::Valid;
}

[[nodiscard]] inline ClockProfileLoadResult loadClockCalibrationProfile(
    const ClockCalibrationProfile& profile,
    const ClockCalibrationContract& contract,
    const std::uint64_t now_ns) noexcept {
    ClockProfileLoadResult result{};
    result.status = validateClockProfile(profile, now_ns);
    if (result.status != ClockProfileStatus::Valid) {
        return result;
    }
    if (profile.producer_domain != contract.producer_domain ||
        profile.consumer_domain != contract.consumer_domain) {
        result.status = ClockProfileStatus::DomainMismatch;
        return result;
    }
    if (profile.minimum_samples < contract.minimum_samples ||
        profile.max_abs_offset_ns > contract.max_abs_offset_ns ||
        profile.max_jitter_ns > contract.max_jitter_ns) {
        result.status = ClockProfileStatus::ContractMismatch;
        return result;
    }
    result.calibration.status = ClockCalibrationStatus::Valid;
    result.calibration.samples = profile.samples;
    result.calibration.offset_ns = profile.offset_ns;
    result.calibration.jitter_ns = profile.jitter_ns;
    return result;
}

}  // namespace kinetic::performance
