#pragma once

#include "kinetic/performance/ClockCalibrationProfile.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::performance {

enum class ClockProfilePublishStatus : std::uint8_t {
    Valid = 0,
    InvalidProfile = 1,
    SlotBusy = 2,
    GenerationExhausted = 3,
};

struct ClockProfilePublishResult final {
    ClockProfilePublishStatus status{ClockProfilePublishStatus::InvalidProfile};
    ClockProfileStatus profile_status{ClockProfileStatus::InvalidCalibration};
    std::uint64_t generation{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockProfilePublishStatus::Valid;
    }
};

enum class ClockProfileReadStatus : std::uint8_t {
    Valid = 0,
    Empty = 1,
    Contended = 2,
    InvalidProfile = 3,
};

struct ClockProfileReadResult final {
    ClockProfileReadStatus status{ClockProfileReadStatus::Empty};
    ClockProfileStatus profile_status{ClockProfileStatus::InvalidCalibration};
    std::uint64_t generation{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockProfileReadStatus::Valid;
    }
};

class ClockProfilePublisher final {
public:
    static constexpr std::size_t kReaderAttempts = 4U;

    ClockProfilePublisher() noexcept = default;
    ClockProfilePublisher(const ClockProfilePublisher&) = delete;
    ClockProfilePublisher& operator=(const ClockProfilePublisher&) = delete;

    [[nodiscard]] ClockProfilePublishResult tryPublish(
        const ClockCalibrationProfile& profile,
        const std::uint64_t now_ns) noexcept {
        const ClockProfileStatus validation =
            validateClockProfile(profile, now_ns);
        if (validation != ClockProfileStatus::Valid) {
            return {ClockProfilePublishStatus::InvalidProfile, validation, 0U};
        }

        const std::uint64_t current = state_.load(std::memory_order_acquire);
        const std::uint64_t generation = current >> 1U;
        if (generation ==
            (std::numeric_limits<std::uint64_t>::max() >> 1U)) {
            return {ClockProfilePublishStatus::GenerationExhausted,
                    ClockProfileStatus::Valid, generation};
        }
        const std::size_t current_index =
            static_cast<std::size_t>(current & 1U);
        const std::size_t target_index = current_index ^ 1U;
        Slot& target = slots_[target_index];
        if (target.readers.load(std::memory_order_acquire) != 0U) {
            return {ClockProfilePublishStatus::SlotBusy,
                    ClockProfileStatus::Valid, generation};
        }

        target.profile = profile;
        const std::uint64_t next_generation = generation + 1U;
        const std::uint64_t next_state =
            (next_generation << 1U) | static_cast<std::uint64_t>(target_index);
        state_.store(next_state, std::memory_order_release);
        return {ClockProfilePublishStatus::Valid, ClockProfileStatus::Valid,
                next_generation};
    }

    [[nodiscard]] ClockProfileReadResult tryRead(
        const std::uint64_t now_ns,
        ClockCalibrationProfile& output) const noexcept {
        for (std::size_t attempt = 0U; attempt < kReaderAttempts; ++attempt) {
            const std::uint64_t observed =
                state_.load(std::memory_order_acquire);
            const std::uint64_t generation = observed >> 1U;
            if (generation == 0U) {
                return {ClockProfileReadStatus::Empty,
                        ClockProfileStatus::InvalidCalibration, 0U};
            }
            const std::size_t index =
                static_cast<std::size_t>(observed & 1U);
            Slot& slot = slots_[index];
            slot.readers.fetch_add(1U, std::memory_order_acq_rel);
            if (state_.load(std::memory_order_acquire) != observed) {
                slot.readers.fetch_sub(1U, std::memory_order_release);
                continue;
            }
            output = slot.profile;
            slot.readers.fetch_sub(1U, std::memory_order_release);
            const ClockProfileStatus validation =
                validateClockProfile(output, now_ns);
            if (validation != ClockProfileStatus::Valid) {
                return {ClockProfileReadStatus::InvalidProfile, validation,
                        generation};
            }
            return {ClockProfileReadStatus::Valid, ClockProfileStatus::Valid,
                    generation};
        }
        return {ClockProfileReadStatus::Contended,
                ClockProfileStatus::InvalidCalibration, 0U};
    }

    [[nodiscard]] std::uint64_t generation() const noexcept {
        return state_.load(std::memory_order_acquire) >> 1U;
    }

private:
    struct alignas(128) Slot final {
        ClockCalibrationProfile profile{};
        mutable std::atomic<std::uint32_t> readers{0U};
    };

    mutable std::array<Slot, 2U> slots_{};
    alignas(64) std::atomic<std::uint64_t> state_{0U};
};

}  // namespace kinetic::performance
