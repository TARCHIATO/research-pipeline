#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::grid {

inline constexpr std::size_t kWidth = 256U;
inline constexpr std::int32_t kLowerOffset = -128;
inline constexpr std::int32_t kUpperOffset = 127;

class CircularGrid final {
public:
    CircularGrid() noexcept { reset(0); }

    void reset(const std::int32_t midpoint_tick) noexcept {
        origin_tick_ = midpoint_tick + kLowerOffset;
        base_index_ = 0U;
        mass_.fill(0.0F);
        bumpRevision();
    }

    // The visible interval is [origin_tick, origin_tick + 255].
    void recenter(const std::int32_t midpoint_tick) noexcept {
        const std::int32_t new_origin = midpoint_tick + kLowerOffset;
        const std::int64_t delta = static_cast<std::int64_t>(new_origin) -
                                   static_cast<std::int64_t>(origin_tick_);
        if (delta == 0) {
            return;
        }
        if (delta <= -static_cast<std::int64_t>(kWidth) ||
            delta >= static_cast<std::int64_t>(kWidth)) {
            reset(midpoint_tick);
            return;
        }

        const std::size_t shift = positiveModulo(delta, kWidth);
        base_index_ = (base_index_ + shift) & (kWidth - 1U);
        if (delta > 0) {
            for (std::int64_t logical = static_cast<std::int64_t>(kWidth) - delta;
                 logical < static_cast<std::int64_t>(kWidth); ++logical) {
                mass_[physicalIndex(static_cast<std::size_t>(logical))] = 0.0F;
            }
        } else {
            for (std::int64_t logical = 0; logical < -delta; ++logical) {
                mass_[physicalIndex(static_cast<std::size_t>(logical))] = 0.0F;
            }
        }
        origin_tick_ = new_origin;
        bumpRevision();
    }

    [[nodiscard]] std::size_t indexForPrice(const std::int32_t price_tick) const noexcept {
        const std::int64_t logical = static_cast<std::int64_t>(price_tick) -
                                     static_cast<std::int64_t>(origin_tick_);
        if (logical < 0 || logical >= static_cast<std::int64_t>(kWidth)) {
            return kWidth;
        }
        return physicalIndex(static_cast<std::size_t>(logical));
    }

    [[nodiscard]] float massAt(const std::int32_t price_tick) const noexcept {
        const std::size_t index = indexForPrice(price_tick);
        return index == kWidth ? 0.0F : mass_[index];
    }

    [[nodiscard]] bool addMass(const std::int32_t price_tick,
                               const float amount) noexcept {
        const std::size_t index = indexForPrice(price_tick);
        if (index == kWidth) {
            return false;
        }
        mass_[index] += amount;
        if (amount != 0.0F) {
            bumpRevision();
        }
        return true;
    }

    [[nodiscard]] std::int32_t priceAtLogical(const std::size_t logical) const noexcept {
        return logical >= kWidth
                   ? 0
                   : origin_tick_ + static_cast<std::int32_t>(logical);
    }

    [[nodiscard]] float massAtLogical(const std::size_t logical) const noexcept {
        return logical >= kWidth ? 0.0F : mass_[physicalIndex(logical)];
    }

    [[nodiscard]] std::int32_t originTick() const noexcept { return origin_tick_; }
    [[nodiscard]] std::size_t baseIndex() const noexcept { return base_index_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

private:
    void bumpRevision() noexcept {
        revision_ = revision_ == std::numeric_limits<std::uint64_t>::max()
                        ? 1U
                        : revision_ + 1U;
    }

    [[nodiscard]] static std::size_t positiveModulo(
        const std::int64_t value, const std::size_t modulus) noexcept {
        const std::int64_t m = static_cast<std::int64_t>(modulus);
        const std::int64_t remainder = value % m;
        return static_cast<std::size_t>(remainder < 0 ? remainder + m : remainder);
    }

    [[nodiscard]] std::size_t physicalIndex(const std::size_t logical) const noexcept {
        return (base_index_ + logical) & (kWidth - 1U);
    }

    std::array<float, kWidth> mass_{};
    std::int32_t origin_tick_{0};
    std::size_t base_index_{0U};
    std::uint64_t revision_{0U};
};

}  // namespace kinetic::grid
