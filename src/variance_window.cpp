#include "research/variance_window.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace research::dimensional {
VarianceWindowAssessment assess_variance_window(RelativeAnnualSigma supplied,
                                                TradingYearSeconds year,
                                                const VarianceWindowEvidence& evidence,
                                                const VarianceWindowPolicy& policy) noexcept {
    VarianceWindowAssessment out{};
    if (evidence.schema != variance_evidence_schema || evidence.end.value <= evidence.begin.value ||
        !std::isfinite(evidence.squared_log_returns) || evidence.squared_log_returns < 0 ||
        !std::isfinite(supplied.value) || supplied.value < 0 || !std::isfinite(year.value) ||
        year.value <= 0 || policy.minimum_span.value == 0 || policy.minimum_returns < 2 ||
        !std::isfinite(policy.maximum_relative_disagreement) ||
        policy.maximum_relative_disagreement <= 0 || policy.maximum_relative_disagreement >= 1)
        return out;
    out.span = {evidence.end.value - evidence.begin.value};
    const long double elapsed = static_cast<long double>(out.span.value) / 1'000'000'000;
    const long double sigma =
        std::sqrt(static_cast<long double>(year.value)) *
        std::sqrt(static_cast<long double>(evidence.squared_log_returns) / elapsed);
    if (!std::isfinite(sigma) || sigma > std::numeric_limits<double>::max() ||
        (evidence.squared_log_returns > 0 && sigma == 0)) {
        out.status = Status::overflow;
        out.reason = VarianceWindowReason::numeric;
        return out;
    }
    out.reconstructed_sigma = {static_cast<double>(sigma)};
    if (sigma > 0 && out.reconstructed_sigma.value == 0) {
        out.status = Status::overflow;
        out.reason = VarianceWindowReason::numeric;
        return out;
    }
    const double scale = std::max(supplied.value, out.reconstructed_sigma.value);
    if (std::abs(supplied.value - out.reconstructed_sigma.value) >
        policy.maximum_relative_disagreement * scale) {
        out.status = Status::incompatible;
        out.reason = VarianceWindowReason::inconsistent_sigma;
        return out;
    }
    if (evidence.return_count < policy.minimum_returns) {
        out.status = Status::unavailable;
        out.reason = VarianceWindowReason::insufficient_returns;
        return out;
    }
    if (out.span.value < policy.minimum_span.value) {
        out.status = Status::infeasible;
        out.reason = VarianceWindowReason::insufficient_span;
        return out;
    }
    out.status = Status::ok;
    out.reason = VarianceWindowReason::none;
    return out;
}
} // namespace research::dimensional
