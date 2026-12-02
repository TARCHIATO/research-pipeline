#ifndef CORE_INTERPRETATION_DELIVERY_ROTATION_POLICY_H
#define CORE_INTERPRETATION_DELIVERY_ROTATION_POLICY_H

#include <cstdint>

namespace core::interpretation {

enum class DeliveryRotationDecision : std::uint8_t {
    Disabled,
    SinkUnavailable,
    ActiveSegmentEmpty,
    BelowThreshold,
    TransactionActive,
    RetryBackoff,
    Rotate,
};

struct DeliveryRotationObservation final {
    std::uint64_t now_ns = 0;
    std::uint64_t active_segment_records = 0;
    std::uint64_t active_segment_bytes = 0;
    bool sink_ready = false;
    bool transaction_active = false;
};

struct DeliveryRotationPolicyStatus final {
    std::uint64_t evaluations = 0;
    std::uint64_t rotation_requests = 0;
    std::uint64_t rotations_succeeded = 0;
    std::uint64_t rotations_failed = 0;
    std::uint64_t transaction_deferrals = 0;
    std::uint64_t backoff_deferrals = 0;
    std::uint64_t next_retry_ns = 0;
    DeliveryRotationDecision last_decision =
        DeliveryRotationDecision::Disabled;
};

// Pure event-loop policy. It never performs I/O and cannot rotate while an
// upstream transaction is open. The caller records each attempted outcome so
// repeated retryable failures are rate-limited deterministically.
class InterpretationDeliveryRotationPolicy final {
public:
    struct Config final {
        // Zero explicitly disables automatic rotation.
        std::uint64_t trigger_bytes = 0;
        std::uint64_t retry_backoff_ns = 1'000'000'000;
    };

    InterpretationDeliveryRotationPolicy() = default;
    explicit InterpretationDeliveryRotationPolicy(Config config) noexcept;

    [[nodiscard]] DeliveryRotationDecision evaluate(
        const DeliveryRotationObservation& observation) noexcept;
    void record_success() noexcept;
    void record_failure(std::uint64_t now_ns) noexcept;

    [[nodiscard]] const Config& config() const noexcept { return config_; }
    [[nodiscard]] const DeliveryRotationPolicyStatus& status()
        const noexcept {
        return status_;
    }

private:
    [[nodiscard]] DeliveryRotationDecision decide(
        DeliveryRotationDecision decision) noexcept;
    [[nodiscard]] static std::uint64_t saturating_add(
        std::uint64_t left, std::uint64_t right) noexcept;

    Config config_{};
    DeliveryRotationPolicyStatus status_{};
};

}  // namespace core::interpretation

#endif
