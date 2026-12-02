#pragma once
#include "research/native_risk.hpp"
#include "research/native_venue.hpp"
#include "research/outbox_dispatch.hpp"
#include <ostream>
namespace research::qualification {
namespace nr = research::native_risk;
namespace nrs = research::native_scenario;
struct ObservedFixture {
    SourceConfig config = native_protocol::profile();
    nrs::Generator generator{nrs::PublicId{}};
    std::unique_ptr<nrs::Emitter> emitter = std::make_unique<nrs::Emitter>(nrs::PublicId{});
    nr::Collector collector{config, {1000000205}};
    SourceInput market{};
    Observation quote{};
    std::uint64_t event{};
    ObservedFixture() {
        (void)emitter->snapshot();
        next();
    }
    void next() {
        const auto q = generator.next().value;
        market = emitter->append(q);
        market.sequence = q.tick + 10;
        quote = {{config.account.identity,
                  q.tick + 1,
                  {market.events[market.count - 1].exchange_timestamp},
                  q.available,
                  Quality::valid,
                  true},
                 {q.bid * 10000},
                 {q.ask * 10000},
                 {static_cast<std::int64_t>(q.bid_size)},
                 {static_cast<std::int64_t>(q.ask_size)}};
        event = 2 * static_cast<std::uint64_t>(q.tick) + 1;
    }
    nr::Plan plan(bool complete = true) {
        return collector.prepare(market, quote, event, complete);
    }
};
struct ObservedNativeEvidence {
    std::uint64_t quotes{}, samples{}, observed_volume{}, version{}, retained{}, forgotten{},
        events{}, orders{}, fills{}, pending{}, withdrawals{}, faults{};
    std::int64_t position{}, cash{}, fees{}, price{}, filled{};
    bool C02{}, costs{}, handed_off{}, closed{}, cancel_requested_after_sample{};
};
struct ObservedDriver {
    SourceConfig config = native_protocol::profile();
    std::unique_ptr<SessionEngine> core = std::make_unique<SessionEngine>(config.account);
    std::unique_ptr<RecordedRuntime> runtime = std::make_unique<RecordedRuntime>(config);
    std::uint64_t source_sequence{}, events{};
    SourceOutcome append(SourceInput i) {
        i.sequence = ++source_sequence;
        auto encoded = encode_source_input(i);
        if (!encoded)
            throw std::runtime_error("observed source encode");
        auto decoded = decode_source_input(encoded.value.view());
        if (!decoded)
            throw std::runtime_error("observed source decode");
        return runtime->apply(
            decoded.value, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) {
                ++events;
                auto out = core->apply(e);
                if ((e.kind == EventKind::accepted || e.kind == EventKind::fill ||
                     e.kind == EventKind::order_closure) &&
                    out.status != Status::ok)
                    throw std::runtime_error("observed fact refused");
                return out;
            });
    }
    const SourceConfig& source_config() const {
        return config;
    }
    SessionEngine& engine() {
        return *core;
    }
};
// Public failure/recovery wiring, with real account and source codecs. Two
// identical runs must reconstruct the same account digest and producer state.
inline std::uint64_t observed_fault_cycle() {
    ObservedDriver d;
    nrs::PublicId id{};
    auto emitter = std::make_unique<nrs::Emitter>(id);
    nrs::Generator generator(id);
    nr::Collector collector(d.config, {id.epoch.value + 205});
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = {id.epoch.value - 1000};
    i.service.kind = ServiceKind::boot;
    i.service.id = 1;
    i.service.authority = 12;
    i.service.boot = 1;
    if (d.append(i).source_status != Status::ok)
        throw std::runtime_error("cycle boot");
    i.available = {id.epoch.value - 900};
    i.service.kind = ServiceKind::calibration;
    i.service.id = 2;
    i.service.expected_boot = 1;
    i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
    if (d.append(i).source_status != Status::ok)
        throw std::runtime_error("cycle calibration");
    if (d.append(emitter->snapshot()).source_status != Status::ok)
        throw std::runtime_error("cycle snapshot");
    i.available = {id.epoch.value + 204};
    i.service.kind = ServiceKind::resume;
    i.service.id = 3;
    if (d.append(i).source_status != Status::ok)
        throw std::runtime_error("cycle resume");
    for (unsigned n = 0; n <= 75; ++n) {
        auto q = generator.next().value;
        auto market = emitter->append(q);
        market.sequence = d.source_sequence + 1;
        if (d.append(market).source_status != Status::ok)
            throw std::runtime_error("cycle market");
        if (n == 42)
            collector = nr::Collector(d.config, q.available);
        auto plan = collector.prepare(market, *d.core->observation(),
                                      d.core->observation_event_sequence(), n != 40);
        if (!plan.emit)
            throw std::runtime_error("cycle no publication");
        const auto result = d.append(plan.input);
        if (n == 39 &&
            (!d.core->risk_state().model_available || d.core->last_outcome().risk_version != 8))
            throw std::runtime_error("cycle did not warm");
        if ((n == 40 || n == 41) &&
            (plan.status != Status::unavailable || result.source_status == Status::ok ||
             d.core->risk_state().model_available || d.core->last_outcome().risk_version != 8 ||
             d.core->last_outcome().native_remaining.value))
            throw std::runtime_error("cycle retained invalid model");
    }
    if (!d.core->risk_state().model_available || d.core->last_outcome().risk_version != 10)
        throw std::runtime_error("cycle explicit restart did not recover");
    return d.core->digest();
}
inline ObservedNativeEvidence observed_native(std::ostream* trace = nullptr,
                                              std::ostream* market_trace = nullptr) {
    ObservedDriver d;
    nrs::PublicId id{nrs::Family::persistent, 0, {1000000000}};
    nrs::Generator generator(id);
    auto emitter = std::make_unique<nrs::Emitter>(id);
    auto venue = std::make_unique<native_venue::Venue>();
    nr::Collector collector(d.config, {id.epoch.value + 205});
    auto append = [&](SourceInput i) {
        auto out = d.append(i);
        if (out.source_status != Status::ok)
            throw std::runtime_error("observed source refused " +
                                     std::to_string(static_cast<unsigned>(i.kind)) + ":" +
                                     std::to_string(static_cast<unsigned>(out.source_status)));
    };
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = {id.epoch.value - 1000};
    i.service.kind = ServiceKind::boot;
    i.service.id = 1;
    i.service.authority = 12;
    i.service.boot = 1;
    append(i);
    i.available = {id.epoch.value - 900};
    i.service.kind = ServiceKind::calibration;
    i.service.id = 2;
    i.service.expected_boot = 1;
    i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
    append(i);
    append(emitter->snapshot());
    i.available = {id.epoch.value + 204};
    i.service.kind = ServiceKind::resume;
    i.service.id = 3;
    append(i);
    struct Adapter {
        ObservedDriver& d;
        const SourceConfig& config() const {
            return d.config;
        }
        const SessionEngine& engine() const {
            return *d.core;
        }
        bool forecast_market_ready() const {
            return d.runtime->forecast_market_ready();
        }
        auto service() const {
            return d.runtime->service();
        }
        const OutboxBook& outbox() const {
            return d.runtime->outbox();
        }
        SourceOutcome append(SourceInput in) {
            return d.append(in);
        }
    } adapter{d};
    BasicOutboxDispatcher<Adapter> dispatcher(adapter);
    ObservedNativeEvidence evidence{};
    evidence.C02 = d.config.account.risk_control.enabled && d.config.risk_producer.enabled;
    evidence.costs = d.config.account.cost_runtime.enabled;
    native_venue::Settlement settled{};
    auto book = [&](const native_venue::Settlement& s) {
        auto facts = native_venue::facts(s, d.core->sequence() + 1);
        if (!facts)
            throw std::runtime_error("observed venue facts");
        for (std::size_t k = 0; k < facts.value.size; ++k) {
            SourceInput action{};
            action.kind = SourceKind::clocked_action;
            action.available = s.arrival;
            action.action = facts.value.events[k];
            action.clock = {1, 77, 1, s.arrival, 0, {}};
            append(action);
        }
        settled = s;
    };
    if (trace)
        *trace << "tick,available,bid,ask,volume,kind,begin,returns,squared_hi,squared_lo,volume_"
                  "hi,volume_lo,raw_sigma,raw_volume,haircutted_volume,status,version\n";
    if (market_trace)
        *market_trace
            << "tick,record,event_type,quantity,exchange,kinetic_sequence,feed_sequence\n";
    for (unsigned n = 0; n < nrs::total; ++n) {
        auto q = generator.next().value;
        while (venue->next_due() && venue->next_due().value.value < q.available.value) {
            auto s = venue->settle(venue->next_due().value);
            if (!s)
                throw std::runtime_error("observed earlier settle");
            book(s.value);
        }
        auto market = emitter->append(q);
        market.sequence = d.source_sequence + 1;
        if (market_trace)
            for (std::size_t k = 0; k < market.count; ++k) {
                const auto& e = market.events[k];
                *market_trace << n << ',' << static_cast<unsigned>(e.record_type) << ','
                              << static_cast<unsigned>(e.event_type) << ',' << e.quantity << ','
                              << e.exchange_timestamp << ',' << e.kinetic_sequence << ','
                              << e.feed_sequence << '\n';
            }
        append(market);
        if (venue->publish(q) != Status::ok)
            throw std::runtime_error("observed venue market");
        while (venue->next_due() && venue->next_due().value == q.available) {
            auto s = venue->settle(q.available);
            if (!s)
                throw std::runtime_error("observed tie settle");
            book(s.value);
        }
        // Use the already available previous-sample risk model. A later sample
        // withdraws the grant and requests cancellation; handed-off facts survive.
        const auto out = d.core->last_outcome();
        if (!evidence.orders && q.segment == nrs::Segment::score &&
            out.native.status == Status::ok && out.native_remaining.value &&
            out.permission.may_increase && out.decision.id &&
            out.native.valid_until.value > q.available.value + 10) {
            SourceInput order{};
            order.kind = SourceKind::clocked_action;
            order.available = {q.available.value + 1};
            order.clock = {1, 77, 1, order.available, 0, {}};
            order.action.kind = EventKind::submit;
            auto amount = out.native_remaining.value;
            order.action.order = {1,
                                  out.decision.id,
                                  d.config.account.identity,
                                  amount > 0 ? Side::buy : Side::sell,
                                  {std::min<std::int64_t>(amount > 0 ? amount : -amount, 4)},
                                  order.available,
                                  0};
            append(order);
            auto now = d.core->now();
            auto clock = [&]() {
                ++now.value;
                return now;
            };
            auto delivered = dispatcher.send(
                DispatchKind::order, 1, clock,
                [&](DispatchKind) { return d.core->transmission_status(1, now); },
                [&](const DispatchCommand& c) {
                    auto status = venue->receive(c, now);
                    return TransportResult{
                        status == Status::ok ? Handoff::handed_off : Handoff::not_sent, now};
                });
            if (delivered.status != Status::ok || delivered.outcome != Handoff::handed_off)
                throw std::runtime_error("observed dispatch");
            evidence.orders = 1;
            evidence.handed_off = true;
        }
        // Quote interval endpoints remain exact market times. The source
        // envelope uses the current clock after a possible handoff.
        const auto* accepted = d.core->observation();
        if (!accepted)
            throw std::runtime_error("observed accepted quote missing");
        auto plan =
            collector.prepare(market, *accepted, d.core->observation_event_sequence(), true);
        if (plan.status != Status::ok || !plan.emit)
            throw std::runtime_error("observed collector " +
                                     std::to_string(static_cast<unsigned>(plan.status)) +
                                     " tick=" + std::to_string(n));
        plan.input.available = d.core->now();
        plan.input.clock.received = plan.input.available;
        const auto outcome = d.append(plan.input);
        if (outcome.source_status != Status::ok && outcome.source_status != Status::unavailable)
            ++evidence.faults;
        auto state = d.runtime->risk_producer_state(*d.core);
        if (evidence.orders && !settled.order &&
            (d.core->delivery(1) && d.core->delivery(1)->active_cancel))
            evidence.cancel_requested_after_sample = true;
        if (state.last_step.emitted_update && !state.last_step.accepted)
            ++evidence.withdrawals;
        const auto& e = state.estimate;
        if (trace)
            *trace << n << ',' << q.available.value << ',' << accepted->bid.value << ','
                   << accepted->ask.value << ',' << plan.input.risk_interval_volume.value << ','
                   << static_cast<unsigned>(plan.input.kind) << ','
                   << plan.input.risk_interval_begin.value << ',' << e.returns << ','
                   << e.squared_hi << ',' << e.squared_lo << ',' << e.volume_hi << ','
                   << e.volume_lo << ',' << e.raw_sigma.value << ',' << e.raw_volume.value << ','
                   << e.haircutted_volume.value << ',' << static_cast<unsigned>(e.status) << ','
                   << state.context.publication_version << '\n';
        if (settled.order)
            break;
    }
    auto state = d.runtime->risk_producer_state(*d.core);
    auto history = d.core->risk_publications();
    const auto& account = d.core->account();
    auto* delivery = d.runtime->outbox().latest(DispatchKind::order, 1);
    evidence.quotes = collector.view().quotes;
    evidence.samples = collector.view().samples;
    evidence.observed_volume = collector.view().volume;
    evidence.version = state.context.publication_version;
    evidence.retained = history.retained;
    evidence.forgotten = history.forgotten_through;
    evidence.events = d.events;
    evidence.fills = account.fill_count;
    evidence.pending =
        static_cast<std::uint64_t>(account.pending_buy.value + account.pending_sell.value);
    evidence.position = account.position.value;
    evidence.cash = account.cash.value;
    evidence.fees = account.fees.value;
    evidence.price = settled.quote_price.value;
    evidence.filled = settled.filled.value;
    evidence.closed = delivery && delivery->phase == DispatchPhase::closed;
    if (!evidence.orders || !settled.order || evidence.faults)
        throw std::runtime_error(
            "observed incomplete full-profile wiring; orders=" + std::to_string(evidence.orders) +
            " faults=" + std::to_string(evidence.faults));
    return evidence;
}
} // namespace research::qualification
