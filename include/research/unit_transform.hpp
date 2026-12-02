#pragma once
#include "research/source_journal.hpp"
namespace research {
struct Rational final {
    std::uint64_t numerator{1}, denominator{1};
};
struct UnitTransform final {
    Rational money{}, quantity{};
    std::uint32_t tick_divisor{1}, lot_divisor{1};
};
[[nodiscard]] Result<std::int64_t> exact_scale(std::int64_t, Rational) noexcept;
[[nodiscard]] Result<SourceConfig> rescale_source_config(const SourceConfig&, UnitTransform,
                                                         std::uint64_t experiment) noexcept;
[[nodiscard]] Result<Event> rescale_event(const Event&, UnitTransform) noexcept;
} // namespace research
