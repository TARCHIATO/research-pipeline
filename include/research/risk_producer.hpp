#pragma once
#include "research/risk_estimator.hpp"
#include "research/risk_runtime.hpp"
namespace research::risk_producer {
struct Config final {
    bool enabled{};
    risk_estimator::Config estimator{};
    std::array<std::uint8_t, 32> provenance{};
    constexpr bool operator==(const Config&) const noexcept = default;
};
[[nodiscard]] Status validate(const Config&, const PipelineConfig&) noexcept;
struct Proposal final {
    Status ingest{Status::unavailable};
    risk_estimator::Estimate estimate{};
    RiskUpdate update{};
    bool publish{true};
};
// Source-WAL inputs are the checkpoint. Rebuild the window by replay, then
// compare/complete the existing account WAL. No second account or clock.
class Producer final {
    Config config_{};
    std::uint64_t publisher_{};
    risk_estimator::Estimator estimator_;
    bool needs_restart_{true};
    [[nodiscard]] Proposal finish(Status, Time, std::uint64_t) const noexcept;

  public:
    Producer(Config c, std::uint64_t publisher) noexcept
        : config_(c), publisher_(publisher), estimator_(c.estimator) {}
    [[nodiscard]] Proposal invalidate(Time, std::uint64_t) noexcept;
    [[nodiscard]] Proposal restart(const Observation&, Time, std::uint64_t) noexcept;
    [[nodiscard]] Proposal sample(const risk_estimator::Sample&, Time, std::uint64_t) noexcept;
    [[nodiscard]] bool requires_restart() const noexcept {
        return needs_restart_;
    }
    [[nodiscard]] risk_estimator::Estimate read(Time t) const noexcept {
        auto result = estimator_.read(t);
        if (needs_restart_) {
            result.status = Status::unavailable;
            result.reason = risk_estimator::Reason::broken_stream;
            result.inputs = {};
        }
        return result;
    }
};
} // namespace research::risk_producer
