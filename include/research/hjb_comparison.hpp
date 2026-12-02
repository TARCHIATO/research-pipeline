#pragma once
#include "research/contracts.hpp"
#include "research/hjb_candidate.hpp"
#include <array>
#include <span>
namespace research::hjb_comparison {
inline constexpr std::uint32_t schema = 1;
inline constexpr std::size_t capacity = 129;
enum class Method : std::uint8_t {
    native_exact,
    native_rk4,
    matched_exact,
    matched_rk4,
    twap,
    informed_exact,
    informed_rk4,
    truth_reference,
    candidate_replay
};
struct Scenario final {
    double eta{1}, risk{}, terminal{1}, inventory{1}, horizon{1}, model_begin{}, model_end{},
        truth_begin{}, truth_end{}, target{};
};
struct Request final {
    Scenario scenario{};
    std::span<const double> exact{}, rk4{};
};
struct Node final {
    double time{}, inventory{}, derivative{};
};
struct BuildResult final {
    Status status{Status::unavailable};
    std::uint32_t steps{}, rhs{};
    std::uint32_t candidate_rhs{}, candidate_flow_rhs{}, candidate_fallback_queries{};
    double candidate_shoot{}, candidate_terminal_error{};
    double exact_raw_terminal{}, rk4_raw_terminal{}, exact_scale{}, rk4_scale{}, model_shoot{},
        truth_shoot{}, rk4_shoot{}, rk4_terminal_error{};
};
struct Point final {
    Status status{Status::unavailable};
    double inventory{}, rate{};
    bool at_terminal{};
};
struct Metrics final {
    Status status{Status::unavailable};
    double terminal_inventory{}, terminal_error{}, impact{}, risk{}, drift{}, terminal{},
        objective{}, exposure{}, time_exposure{}, inventory_square_time{}, minimum_inventory{},
        maximum_inventory{}, minimum_rate{}, maximum_rate{}, quadrature_delta{};
    bool comparable{}, sampled_buying{}, sampled_short{}, sampled_excess_inventory{};
};
class Workspace final {
    Scenario scenario_{};
    BuildResult result_{};
    std::uint32_t count_{};
    std::array<std::array<double, capacity>, 2> native_{}, integrals_{};
    std::array<Node, capacity> nodes_{}, candidate_nodes_{};
    hjb_candidate::Grid candidate_{};
    friend BuildResult build(Workspace&, const Request&) noexcept;
    friend Point sample(const Workspace&, Method, double) noexcept;

  public:
    [[nodiscard]] bool ready() const noexcept {
        return count_ != 0;
    }
    [[nodiscard]] Scenario scenario() const noexcept {
        return scenario_;
    }
    [[nodiscard]] BuildResult result() const noexcept {
        return result_;
    }
    [[nodiscard]] std::span<const Node> nodes() const noexcept {
        return {nodes_.data(), count_};
    }
    [[nodiscard]] std::span<const Node> replay_nodes() const noexcept {
        return {candidate_nodes_.data(), count_};
    }
    [[nodiscard]] std::span<const hjb_candidate::Node> candidate_coefficients() const noexcept {
        return ready() ? candidate_.nodes() : std::span<const hjb_candidate::Node>{};
    }
    [[nodiscard]] std::span<const double> native_nodes(unsigned which) const noexcept {
        return which < 2 ? std::span(native_[which]).first(count_) : std::span<const double>{};
    }
};
// Supplied native coefficients are in physical time, not remaining time.
// Workspace owns its inputs. Failed rebuild invalidates former readiness.
[[nodiscard]] BuildResult build(Workspace&, const Request&) noexcept;
[[nodiscard]] Point sample(const Workspace&, Method, double) noexcept;
[[nodiscard]] Metrics measure(const Workspace&, Method) noexcept;
[[nodiscard]] double soft_residual(const Scenario&) noexcept;
} // namespace research::hjb_comparison
