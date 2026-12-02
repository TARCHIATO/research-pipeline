#pragma once

#include "kinetic/performance/ThreadAffinity.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

// Deployment roles are deliberately descriptive. The engine does not create,
// pin or reprioritize threads; the supervisor owns the lifecycle and may use
// this matrix as a pre-flight contract before starting the process.
enum class ThreadRole : std::uint8_t {
    Consumer = 0,
    Math = 1,
    Replay = 2,
    Control = 3,
};

struct AffinityBinding final {
    ThreadRole role{ThreadRole::Consumer};
    int cpu{-1};
    bool required{true};
};

enum class AffinityMatrixStatus : std::uint8_t {
    Valid = 0,
    Empty = 1,
    InvalidCpu = 2,
    DuplicateRole = 3,
    DuplicateCpu = 4,
    TooManyBindings = 5,
};

struct AffinityMatrixResult final {
    AffinityMatrixStatus status{AffinityMatrixStatus::Valid};
    std::size_t index{};

    [[nodiscard]] bool valid() const noexcept {
        return status == AffinityMatrixStatus::Valid;
    }
};

struct AffinityApplyResult final {
    AffinityMatrixStatus matrix_status{AffinityMatrixStatus::Valid};
    AffinityResult affinity{};
    bool configured{false};

    [[nodiscard]] bool applied() const noexcept {
        return configured && matrix_status == AffinityMatrixStatus::Valid &&
               affinity.applied();
    }
};

template <std::size_t MaxBindings>
class AffinityMatrix final {
public:
    [[nodiscard]] AffinityMatrixResult add(const AffinityBinding binding) noexcept {
        if (size_ >= MaxBindings) {
            return {AffinityMatrixStatus::TooManyBindings, size_};
        }
        if (binding.cpu < 0) {
            return {AffinityMatrixStatus::InvalidCpu, size_};
        }
        for (std::size_t index = 0U; index < size_; ++index) {
            if (bindings_[index].role == binding.role) {
                return {AffinityMatrixStatus::DuplicateRole, index};
            }
            if (bindings_[index].cpu == binding.cpu) {
                return {AffinityMatrixStatus::DuplicateCpu, index};
            }
        }
        bindings_[size_] = binding;
        ++size_;
        return {AffinityMatrixStatus::Valid, size_ - 1U};
    }

    [[nodiscard]] AffinityMatrixResult validate() const noexcept {
        if (size_ == 0U) {
            return {AffinityMatrixStatus::Empty, 0U};
        }
        for (std::size_t index = 0U; index < size_; ++index) {
            if (bindings_[index].cpu < 0) {
                return {AffinityMatrixStatus::InvalidCpu, index};
            }
            for (std::size_t other = index + 1U; other < size_; ++other) {
                if (bindings_[index].role == bindings_[other].role) {
                    return {AffinityMatrixStatus::DuplicateRole, other};
                }
                if (bindings_[index].cpu == bindings_[other].cpu) {
                    return {AffinityMatrixStatus::DuplicateCpu, other};
                }
            }
        }
        return {AffinityMatrixStatus::Valid, size_};
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    [[nodiscard]] const AffinityBinding* find(const ThreadRole role) const noexcept {
        for (std::size_t index = 0U; index < size_; ++index) {
            if (bindings_[index].role == role) {
                return &bindings_[index];
            }
        }
        return nullptr;
    }

    // Explicit call-site only. A missing optional role is not an error; a
    // missing required role is reported as not configured by the caller.
    [[nodiscard]] AffinityApplyResult applyCurrentThread(
        const ThreadRole role) const noexcept {
        const AffinityMatrixResult matrix = validate();
        if (!matrix.valid()) {
            return {matrix.status, {}, false};
        }
        const AffinityBinding* binding = find(role);
        if (binding == nullptr) {
            return {AffinityMatrixStatus::Empty, {}, false};
        }
        return {AffinityMatrixStatus::Valid, pinCurrentThread(binding->cpu), true};
    }

private:
    std::array<AffinityBinding, MaxBindings> bindings_{};
    std::size_t size_{0U};
};

}  // namespace kinetic::performance
