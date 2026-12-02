#pragma once
#include "research/native_venue.hpp"
#include "research/outbox_dispatch.hpp"
namespace research::qualification {
namespace nv = research::native_venue;
namespace ns = research::native_scenario;
// Handwritten PUBLIC execution boundary fixtures, not economic DGP trials.
struct VenueFixture {
    std::unique_ptr<nv::Venue> venue;
    ns::Generator generator{ns::PublicId{}};
    ns::Quote quote{};
    explicit VenueFixture(nv::Config config = {}, unsigned preload = 10)
        : venue(std::make_unique<nv::Venue>(config)) {
        for (unsigned n = 0; n < ns::warmup; ++n) {
            quote = generator.next().value;
            if (venue->publish(quote) != Status::ok)
                throw std::runtime_error("venue fixture warmup");
        }
        for (unsigned n = 0; n < preload; ++n)
            step();
    }
    void step(std::int64_t bid = 9999, std::int64_t ask = 10001, std::uint64_t buys = 1000,
              std::uint64_t sells = 100, std::uint64_t volume = 10) {
        quote = generator.next().value;
        quote.bid = bid;
        quote.ask = ask;
        quote.bid_size = buys;
        quote.ask_size = sells;
        quote.executed_bid = volume / 2;
        quote.executed_ask = volume - quote.executed_bid;
        if (venue->publish(quote) != Status::ok)
            throw std::runtime_error("venue fixture publish");
    }
    DispatchCommand command(std::uint64_t id = 1, Side side = Side::buy,
                            std::int64_t qty = 4) const {
        DispatchCommand c{};
        c.attempt = id;
        c.reference = id;
        c.payload_hash = id + 17;
        c.order = {id, 1, venue->config().identity, side, {qty}, {quote.available.value + 1}, 0};
        c.limit = {side == Side::buy ? 100100000 : 99900000};
        c.maximum_fee_per_asset = {1000};
        c.valid_until = {quote.available.value + 5000000};
        return c;
    }
    nv::Settlement resolve() {
        const auto due = venue->next_due();
        if (!due)
            throw std::runtime_error("venue fixture no arrival");
        while (quote.available.value + ns::cadence <= due.value.value)
            step();
        const auto result = venue->settle(due.value);
        if (!result)
            throw std::runtime_error("venue fixture settle");
        return result.value;
    }
};
// Public wiring profile: C02/cost production orchestration is deliberately not
// substituted with declared estimates. It remains future E01-03 work.
struct VenueNative {
    SourceConfig config = native_protocol::profile();
    std::unique_ptr<SessionEngine> core;
    std::unique_ptr<RecordedRuntime> runtime;
    std::uint64_t source_sequence{}, fact_count{};
    VenueNative() {
        config.account.risk_control = {};
        config.risk_producer = {};
        config.account.cost_runtime = {};
        core = std::make_unique<SessionEngine>(config.account);
        runtime = std::make_unique<RecordedRuntime>(config);
    }
    SourceOutcome append(SourceInput i) {
        i.sequence = ++source_sequence;
        const auto bytes = encode_source_input(i);
        if (!bytes)
            throw std::runtime_error("venue native input codec");
        const auto canonical = decode_source_input(bytes.value.view());
        if (!canonical)
            throw std::runtime_error("venue native decode");
        return runtime->apply(
            canonical.value, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) {
                ++fact_count;
                return core->apply(e);
            });
    }
    SessionEngine& engine() {
        return *core;
    }
    const SourceConfig& source_config() const {
        return config;
    }
};
struct NativeVenueEvidence {
    std::uint64_t orders{}, settled{}, fills{}, pending{}, events{};
    std::int64_t position{}, cash{}, fees{}, filled_quantity{}, arrival_price{};
    bool handed_off{}, closed{}, deadline_before_arrival{};
};
inline NativeVenueEvidence native_venue_roundtrip() {
    VenueNative driver;
    const ns::PublicId id{ns::Family::persistent, 0, {1000000000}};
    auto emitter = std::make_unique<ns::Emitter>(id);
    ns::Generator generator(id);
    auto venue = std::make_unique<nv::Venue>();
    auto append = [&](SourceInput i) {
        const auto out = driver.append(i);
        if (out.source_status != Status::ok)
            throw std::runtime_error("native venue source status=" +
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
        VenueNative& d;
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
        SourceOutcome append(SourceInput i) {
            return d.append(i);
        }
    } adapter{driver};
    BasicOutboxDispatcher<Adapter> dispatcher(adapter);
    bool submitted = false;
    DispatchOutcome delivery{};
    Time expiry{};
    nv::Settlement settled{};
    auto book = [&](const nv::Settlement& s) {
        const auto facts = nv::facts(s, driver.core->sequence() + 1);
        if (!facts)
            throw std::runtime_error("venue facts");
        for (std::size_t k = 0; k < facts.value.size; ++k) {
            SourceInput input{};
            input.kind = SourceKind::clocked_action;
            input.available = s.arrival;
            input.action = facts.value.events[k];
            input.clock = {1, 77, 1, s.arrival, 0, {}};
            append(input);
        }
        settled = s;
    };
    for (unsigned n = 0; n < ns::total; ++n) {
        const auto q = generator.next().value;
        while (venue->next_due() && venue->next_due().value.value < q.available.value) {
            auto s = venue->settle(venue->next_due().value);
            if (!s)
                throw std::runtime_error("venue earlier due");
            book(s.value);
        }
        append(emitter->append(q));
        if (venue->publish(q) != Status::ok)
            throw std::runtime_error("venue actual market");
        while (venue->next_due() && venue->next_due().value == q.available) {
            auto s = venue->settle(q.available);
            if (!s)
                throw std::runtime_error("venue tie due");
            book(s.value);
        }
        if (!submitted && q.segment == ns::Segment::score) {
            const auto& out = driver.core->last_outcome();
            const auto amount = out.native_remaining.value;
            if (amount && out.native.status == Status::ok &&
                out.native.valid_until.value > q.available.value + 10 && out.decision.id &&
                out.permission.may_increase) {
                SourceInput order{};
                order.kind = SourceKind::clocked_action;
                order.available = {q.available.value + 1};
                order.clock = {1, 77, 1, order.available, 0, {}};
                order.action.kind = EventKind::submit;
                order.action.order = {1,
                                      out.decision.id,
                                      driver.config.account.identity,
                                      amount > 0 ? Side::buy : Side::sell,
                                      {std::min<std::int64_t>(amount > 0 ? amount : -amount, 4)},
                                      order.available,
                                      0};
                append(order);
                auto now = driver.core->now();
                auto clock = [&]() {
                    now.value++;
                    return now;
                };
                delivery = dispatcher.send(
                    DispatchKind::order, 1, clock,
                    [&](DispatchKind) { return driver.core->transmission_status(1, now); },
                    [&](const DispatchCommand& command) {
                        expiry = command.valid_until;
                        const auto status = venue->receive(command, now);
                        return TransportResult{
                            status == Status::ok ? Handoff::handed_off : Handoff::not_sent, now};
                    });
                if (delivery.status != Status::ok || !delivery.called ||
                    delivery.outcome != Handoff::handed_off)
                    throw std::runtime_error("venue native dispatch");
                submitted = true;
            }
        }
        if (settled.order)
            break;
    }
    if (!submitted || !settled.order)
        throw std::runtime_error("venue native no eligible dispatch/settlement");
    const auto* a = driver.runtime->outbox().latest(DispatchKind::order, 1);
    const auto& account = driver.core->account();
    return {venue->view().admitted,
            venue->view().completed,
            account.fill_count,
            static_cast<std::uint64_t>(account.pending_buy.value + account.pending_sell.value),
            driver.fact_count,
            account.position.value,
            account.cash.value,
            account.fees.value,
            settled.filled.value,
            settled.quote_price.value,
            delivery.outcome == Handoff::handed_off,
            a && a->phase == DispatchPhase::closed,
            expiry.value < settled.arrival.value};
}
} // namespace research::qualification
