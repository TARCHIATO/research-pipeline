#pragma once
#include "research/hjb_oracle.hpp"
#include <array>
namespace research::hjb_candidate {
inline constexpr std::uint32_t schema = 1;
inline constexpr std::size_t node_capacity = 4097;
enum class Interpolation : std::uint8_t { linear, hermite };
enum class Reason : std::uint8_t {
    ready,
    input,
    capacity,
    budget,
    numerical,
    resolution,
    grid_unavailable,
    range
};
struct Node final {
    double time{}, a{}, b{}, c{}, da{}, db{}, dc{}; // derivatives in physical time
    std::uint32_t segment{};
    constexpr bool operator==(const Node&) const noexcept = default;
};
struct BuildRequest final {
    std::span<const hjb_oracle::Knot> knots{};
    double terminal{};
    std::uint32_t subdivisions{64}, rhs_budget{65536};
};
struct BuildResult final {
    Status status{Status::unavailable};
    Reason reason{Reason::input};
    std::uint32_t nodes{}, rhs_evaluations{}, required_rhs{}, bad_cell{};
};
struct Evaluation final {
    Status status{Status::unavailable};
    Reason reason{Reason::grid_unavailable};
    double a{}, b{}, c{}, value{}, gradient{}, unconstrained_sell_rate{}, eta{}, risk{}, drift{};
    std::uint32_t lower{}, linear_fallbacks{}; // mask 1: A, 2: C; reported component fallback
    bool at_terminal{}, sell_only_instantaneous{};
};
class Grid final {
    std::array<Node, node_capacity> nodes_{};
    std::array<hjb_oracle::Knot, hjb_oracle::knot_capacity> curve_{};
    std::size_t count_{}, knots_{};
    friend BuildResult build(Grid&, const BuildRequest&) noexcept;
    friend Evaluation evaluate(const Grid&, double, double, Interpolation) noexcept;

  public:
    [[nodiscard]] bool ready() const noexcept {
        return count_ != 0;
    }
    [[nodiscard]] std::span<const Node> nodes() const noexcept {
        return {nodes_.data(), count_};
    }
    [[nodiscard]] std::span<const hjb_oracle::Knot> curve() const noexcept {
        return {curve_.data(), knots_};
    }
};
// Caller owns the fixed workspace and serializes rebuild/publication. A failed
// rebuild invalidates the former grid. No journal, Forecast or order authority.
[[nodiscard]] BuildResult build(Grid&, const BuildRequest&) noexcept;
[[nodiscard]] Evaluation evaluate(const Grid&, double physical_time, double inventory,
                                  Interpolation = Interpolation::hermite) noexcept;
} // namespace research::hjb_candidate
