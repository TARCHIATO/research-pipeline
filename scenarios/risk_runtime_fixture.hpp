#pragma once
#include "research/journal.hpp"
#include <stdexcept>
namespace research::qualification {
inline PipelineConfig risk_config() {
    PipelineConfig c{};
    c.initial_cash = {2000 * money_scale};
    c.forecast.horizon = {1000000};
    c.forecast.ttl = {1000000};
    c.forecast.imbalance_coefficient = .02;
    c.forecast.variance = .000002;
    c.forecast.ambiguity = .0003;
    c.target = {0, 200, {8}};
    c.risk = {{8}, {900 * money_scale}, .1};
    c.tracking.max_child = {4};
    c.fee_per_asset = {100};
    c.capital.enabled = true;
    c.capital.max_short = {8};
    c.accounting = {7, 8, 9};
    c.cost_runtime = {true, 900, 1, {0}, {UINT64_MAX}, c.forecast.horizon, {}};
    c.cost_runtime.model.fee_per_asset = c.fee_per_asset;
    c.risk_control.enabled = true;
    c.risk_control.source = 30;
    auto& b = c.risk_control.budget;
    b.risk_horizon = c.forecast.horizon;
    b.liquidation_horizon = {5000000};
    b.input_ttl = {1000000};
    b.max_position = b.max_short = {8};
    b.max_notional = c.risk.max_notional;
    b.max_child = {4};
    b.risk_money = {2000000};
    b.stress_loss = {100000000};
    return c;
}
inline RiskUpdate risk_publication(const PipelineConfig& c, const Observation& o,
                                   std::uint64_t expected, Time now, Quantity volume = {1000}) {
    RiskUpdate u{};
    u.source = c.risk_control.source;
    u.expected_version = expected;
    u.version = expected + 1;
    u.inputs = {o.stamp,
                now,
                {o.stamp.available.value + c.risk_control.budget.input_ttl.value},
                c.risk_control.budget.risk_horizon,
                c.risk_control.budget.liquidation_horizon,
                {1000000},
                {5000000},
                {(o.ask.value - o.bid.value + 1) / 2 + c.fee_per_asset.value},
                volume,
                28,
                1,
                risk_budget::Origin::declared_scenario};
    u.provenance.fill(7);
    u.provenance[0] = static_cast<std::uint8_t>(u.version & 255U);
    return u;
}
class RiskDriver {
  public:
    PipelineConfig config;
    std::unique_ptr<SessionEngine> memory;
    std::unique_ptr<DurableSession> journal;
    std::uint64_t seq{}, time{999}, quotes{};
    Observation quote{};
    Event last{};
    explicit RiskDriver(PipelineConfig c = risk_config(), const std::filesystem::path& path = {})
        : config(c) {
        if (path.empty())
            memory = std::make_unique<SessionEngine>(c);
        else
            journal = DurableSession::create(path, c);
        if (!core().valid_config())
            throw std::runtime_error("risk config");
    }
    const SessionEngine& core() const {
        return journal ? journal->engine() : *memory;
    }
    EventOutcome emit(Event e, Status expected = Status::ok) {
        e.sequence = ++seq;
        e.available = {++time};
        last = e;
        EventOutcome out{};
        if (journal) {
            auto d = journal->append(e);
            if (!d.committed)
                throw std::runtime_error("risk commit");
            out = d.outcome;
        } else
            out = memory->apply(e);
        if (!out.consumed || out.status != expected)
            throw std::runtime_error("risk event " + std::to_string(seq) + " got " +
                                     std::to_string(static_cast<unsigned>(out.status)) +
                                     " expected " +
                                     std::to_string(static_cast<unsigned>(expected)));
        return out;
    }
    EventOutcome market(Status expected = Status::ok) {
        Event e{};
        e.kind = EventKind::observation;
        quote = {{{1, 1, 1}, ++quotes, {time + 1}, {time + 1}, Quality::valid, true},
                 {99999990},
                 {100000010},
                 {3000},
                 {1000}};
        e.observation = quote;
        return emit(e, expected);
    }
    EventOutcome update(Quantity volume = {1000}, Status expected = Status::ok) {
        Event e{};
        e.kind = EventKind::risk_update;
        e.risk_update =
            risk_publication(config, quote, core().last_outcome().risk_version, {time + 1}, volume);
        return emit(e, expected);
    }
    EventOutcome submit(std::uint64_t id, std::int64_t q) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id,
                   core().last_outcome().decision.id,
                   config.identity,
                   q > 0 ? Side::buy : Side::sell,
                   {std::abs(q)},
                   {time + 1},
                   0};
        return emit(e);
    }
    EventOutcome fact(EventKind kind, std::uint64_t ref, Time exchange = {}) {
        Event e{};
        e.kind = kind;
        e.reference = ref;
        e.exchange = exchange;
        return emit(e);
    }
};
} // namespace research::qualification
