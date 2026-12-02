#include "core/InterpretationDeliveryRotationPolicy.h"

#include <limits>

namespace core::interpretation {

InterpretationDeliveryRotationPolicy::InterpretationDeliveryRotationPolicy(
    Config config) noexcept
    : config_(config) {}

DeliveryRotationDecision InterpretationDeliveryRotationPolicy::decide(
    DeliveryRotationDecision decision) noexcept {
    status_.last_decision = decision;
    return decision;
}

DeliveryRotationDecision InterpretationDeliveryRotationPolicy::evaluate(
    const DeliveryRotationObservation& observation) noexcept {
    ++status_.evaluations;
    if (config_.trigger_bytes == 0)
        return decide(DeliveryRotationDecision::Disabled);
    if (!observation.sink_ready)
        return decide(DeliveryRotationDecision::SinkUnavailable);
    if (observation.active_segment_records == 0)
        return decide(DeliveryRotationDecision::ActiveSegmentEmpty);
    if (observation.active_segment_bytes < config_.trigger_bytes)
        return decide(DeliveryRotationDecision::BelowThreshold);
    if (observation.transaction_active) {
        ++status_.transaction_deferrals;
        return decide(DeliveryRotationDecision::TransactionActive);
    }
    if (observation.now_ns < status_.next_retry_ns) {
        ++status_.backoff_deferrals;
        return decide(DeliveryRotationDecision::RetryBackoff);
    }
    ++status_.rotation_requests;
    return decide(DeliveryRotationDecision::Rotate);
}

void InterpretationDeliveryRotationPolicy::record_success() noexcept {
    ++status_.rotations_succeeded;
    status_.next_retry_ns = 0;
}

void InterpretationDeliveryRotationPolicy::record_failure(
    std::uint64_t now_ns) noexcept {
    ++status_.rotations_failed;
    status_.next_retry_ns = saturating_add(
        now_ns, config_.retry_backoff_ns);
}

std::uint64_t InterpretationDeliveryRotationPolicy::saturating_add(
    std::uint64_t left, std::uint64_t right) noexcept {
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    return right > maximum - left ? maximum : left + right;
}

}  // namespace core::interpretation
