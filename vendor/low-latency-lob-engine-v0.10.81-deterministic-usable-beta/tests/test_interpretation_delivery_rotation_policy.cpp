#include <cassert>
#include <cstdint>
#include <limits>

#include "core/InterpretationDeliveryRotationPolicy.h"

using namespace core::interpretation;

int main() {
    DeliveryRotationObservation observation{
        100, 1, 1000, true, false};

    InterpretationDeliveryRotationPolicy disabled;
    assert(disabled.evaluate(observation) ==
           DeliveryRotationDecision::Disabled);

    InterpretationDeliveryRotationPolicy policy({1000, 50});
    observation.sink_ready = false;
    assert(policy.evaluate(observation) ==
           DeliveryRotationDecision::SinkUnavailable);
    observation.sink_ready = true;
    observation.active_segment_records = 0;
    assert(policy.evaluate(observation) ==
           DeliveryRotationDecision::ActiveSegmentEmpty);
    observation.active_segment_records = 1;
    observation.active_segment_bytes = 999;
    assert(policy.evaluate(observation) ==
           DeliveryRotationDecision::BelowThreshold);
    observation.active_segment_bytes = 1000;
    observation.transaction_active = true;
    assert(policy.evaluate(observation) ==
           DeliveryRotationDecision::TransactionActive);
    observation.transaction_active = false;
    assert(policy.evaluate(observation) == DeliveryRotationDecision::Rotate);
    policy.record_failure(observation.now_ns);
    assert(policy.status().next_retry_ns == 150);
    observation.now_ns = 149;
    assert(policy.evaluate(observation) ==
           DeliveryRotationDecision::RetryBackoff);
    observation.now_ns = 150;
    assert(policy.evaluate(observation) == DeliveryRotationDecision::Rotate);
    policy.record_success();

    const auto status = policy.status();
    assert(status.evaluations == 7);
    assert(status.rotation_requests == 2);
    assert(status.rotations_succeeded == 1);
    assert(status.rotations_failed == 1);
    assert(status.transaction_deferrals == 1);
    assert(status.backoff_deferrals == 1);
    assert(status.next_retry_ns == 0);

    InterpretationDeliveryRotationPolicy saturated({1, 10});
    saturated.record_failure(std::numeric_limits<std::uint64_t>::max() - 5);
    assert(saturated.status().next_retry_ns ==
           std::numeric_limits<std::uint64_t>::max());
    return 0;
}
