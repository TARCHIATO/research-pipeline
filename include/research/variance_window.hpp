#pragma once
#include "research/dimensional.hpp"
namespace research::dimensional {
inline constexpr std::uint32_t variance_evidence_schema = 1;
struct VarianceWindowEvidence final {
    std::uint32_t schema{variance_evidence_schema};
    Time begin{}, end{};
    std::uint64_t return_count{};
    double squared_log_returns{};
};
struct VarianceWindowPolicy final {
    Duration minimum_span{}; // Explicit research mandate; zero is invalid.
    std::uint64_t minimum_returns{2};
    double maximum_relative_disagreement{1e-8};
};
enum class VarianceWindowReason : std::uint8_t {
    none,
    invalid_evidence,
    numeric,
    inconsistent_sigma,
    insufficient_returns,
    insufficient_span
};
struct VarianceWindowAssessment final {
    Duration span{};
    RelativeAnnualSigma reconstructed_sigma{};
    VarianceWindowReason reason{VarianceWindowReason::invalid_evidence};
    Status status{Status::invalid};
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == Status::ok;
    }
};
// Evidence must come from the same producer/input as the MacroSignal. This
// checks arithmetic and the declared observation window, not statistical
// calibration or the authenticity of an external evidence source.
[[nodiscard]] VarianceWindowAssessment assess_variance_window(RelativeAnnualSigma,
                                                              TradingYearSeconds,
                                                              const VarianceWindowEvidence&,
                                                              const VarianceWindowPolicy&) noexcept;
} // namespace research::dimensional
