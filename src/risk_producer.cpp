#include "research/risk_producer.hpp"
#include "research/simulation.hpp"
#include <algorithm>
namespace research::risk_producer {
Status validate(const Config& c, const PipelineConfig& account) noexcept {
    if (!c.enabled)
        return c == Config{} ? Status::ok : Status::invalid;
    const auto& e = c.estimator;
    const auto& b = account.risk_control.budget;
    if (risk_estimator::validate(e) != Status::ok || !valid_risk_runtime(account) ||
        !account.risk_control.enabled || e.identity != account.identity ||
        e.risk_horizon != b.risk_horizon || e.liquidation_horizon != b.liquidation_horizon ||
        e.ttl.value > b.input_ttl.value || e.fee_per_asset.value < account.fee_per_asset.value ||
        std::none_of(c.provenance.begin(), c.provenance.end(), [](auto x) { return x != 0; }))
        return Status::incompatible;
    return Status::ok;
}
Proposal Producer::finish(Status status, Time now, std::uint64_t version) const noexcept {
    Proposal p{};
    p.ingest = status;
    p.estimate = read(now);
    p.publish = status != Status::duplicate || p.estimate.status != Status::ok;
    p.update.source = publisher_;
    p.update.expected_version = version;
    p.update.version = version == UINT64_MAX ? 0 : version + 1;
    p.update.provenance = config_.provenance;
    // An empty input deliberately fails the existing C02 validator, withdrawing
    // the last accepted model. Warming/restart/broken streams cannot retain it.
    if ((status == Status::ok || status == Status::duplicate) && p.estimate.status == Status::ok)
        p.update.inputs = p.estimate.inputs;
    return p;
}
Proposal Producer::invalidate(Time now, std::uint64_t version) noexcept {
    needs_restart_ = true;
    return finish(Status::unavailable, now, version);
}
Proposal Producer::restart(const Observation& o, Time now, std::uint64_t version) noexcept {
    const auto status = estimator_.restart(o, now);
    needs_restart_ = status != Status::ok;
    return finish(status, now, version);
}
Proposal Producer::sample(const risk_estimator::Sample& s, Time now,
                          std::uint64_t version) noexcept {
    return finish(needs_restart_ ? Status::wrong_state : estimator_.push(s, now), now, version);
}
} // namespace research::risk_producer
