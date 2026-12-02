#pragma once
#include "research/hjb_candidate.hpp"
#include "research/published_forecast.hpp"
namespace research::hjb_reference {
inline constexpr std::uint32_t schema = 1;
enum class Shape : std::uint8_t { constant, linear_to_zero };
enum class Cause : std::uint8_t {
    ready,
    mapping,
    frame,
    plan,
    missing,
    provenance,
    publication,
    clock,
    expired,
    window,
    irregular_labels,
    support,
    numeric,
    zero_reference
};
enum class Selection : std::uint8_t { none, informed, zero_drift };
struct Mapping final {
    Identity identity{};
    std::uint64_t source{}, model_version{}, version{}, minimum_support{128};
    ModelDigest model_sha256{}, definition_sha256{};
    Time model_available{}, available{}, valid_until{};
    Duration latency{}, horizon{}, label_max_wait{}, maximum_basis_age{}, maximum_publication_age{};
    Shape shape{Shape::constant};
};
struct Context final {
    Time now{};
    Stamp basis{};
    std::uint64_t observation_event{}, latest_publication_event{}, mapping_version{};
};
struct Plan final {
    Time start{}, end{};
};
struct Request final {
    Mapping mapping{};
    Context context{};
    PublishedForecast forecast{};
    std::uint64_t publication_event{};
    Plan plan{};
    bool present{};
};
struct Conversion final {
    Status status{Status::unavailable};
    Cause cause{Cause::missing};
    Shape shape{Shape::constant};
    Time entry{}, exit{}, decision_until{};
    double original_mean{}, horizon_seconds{}, duration_seconds{}, drift_begin{}, drift_end{},
        slice_mean{};
    bool fallback_eligible{};
};
struct Economics final {
    double eta{1}, risk{}, terminal{};
};
struct Build final {
    Time built_at{}, reference_until{};
    std::uint64_t model_version{}, mapping_version{}, publication_event{};
    Status status{Status::unavailable};
    Selection selection{Selection::none};
    Conversion conversion{};
    hjb_candidate::BuildResult numerical{};
};
// Reference conversion under an explicitly declared exact-window profile.
// Digests bind supplied declarations; they are not evidence of calibration.
[[nodiscard]] Conversion convert(const Request&) noexcept;
// Caller owns the fixed workspace. Invalid inputs clear the former grid.
// Only missing/expired signals on a coherent frame may select explicit fallback.
[[nodiscard]] Build build(hjb_candidate::Grid&, const Request&, Economics,
                          std::uint32_t subdivisions = 64, bool allow_zero_drift = false) noexcept;
// Owns the grid and its accepted frame; every read checks the latest context.
class Reference final {
    hjb_candidate::Grid grid_{};
    Build result_{};
    Context context_{};
    Plan plan_{};

  public:
    [[nodiscard]] Build rebuild(const Request&, Economics, std::uint32_t subdivisions = 64,
                                bool allow_zero_drift = false) noexcept;
    [[nodiscard]] hjb_candidate::Evaluation evaluate(const Context&, Time at,
                                                     double inventory) const noexcept;
    [[nodiscard]] bool ready() const noexcept {
        return result_.status == Status::ok && grid_.ready();
    }
    [[nodiscard]] const Build& result() const noexcept {
        return result_;
    }
};
} // namespace research::hjb_reference
