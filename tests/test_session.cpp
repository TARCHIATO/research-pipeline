#include "research/session.hpp"
#include <algorithm>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace research;
unsigned checks{};
void require(bool value, const char* expression, int line) {
    ++checks;
    if (!value)
        throw std::runtime_error(std::string(expression) + " line " + std::to_string(line));
}
#define CHECK(...) require(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
PipelineConfig config() {
    PipelineConfig c{};
    c.forecast.imbalance_coefficient = .1;
    return c;
}
Observation quote(std::uint64_t seq, Time t, bool snapshot = false) {
    return {{{1, 1, 1}, seq, t, t, Quality::valid, snapshot},
            {99'995'000},
            {100'005'000},
            {1000},
            {100}};
}
struct Driver {
    std::unique_ptr<SessionEngine> engine;
    std::uint64_t seq{};
    explicit Driver(PipelineConfig c = config()) : engine(std::make_unique<SessionEngine>(c)) {}
    EventOutcome dispatch(Event e) {
        e.sequence = ++seq;
        return engine->apply(e);
    }
    EventOutcome market(std::uint64_t source, Time now, bool snapshot = false) {
        Event e{};
        e.available = now;
        e.kind = EventKind::observation;
        e.observation = quote(source, now, snapshot);
        return dispatch(e);
    }
    EventOutcome submit(std::uint64_t id, std::int64_t quantity, Time now, Side side = Side::buy) {
        Event e{};
        e.available = now;
        e.kind = EventKind::submit;
        e.order = {id, 1, {1, 1, 1}, side, {quantity}, now};
        return dispatch(e);
    }
    EventOutcome response(EventKind kind, std::uint64_t reference, Time now, Time exchange = {}) {
        Event e{};
        e.available = now;
        e.kind = kind;
        e.reference = reference;
        e.exchange = exchange;
        return dispatch(e);
    }
    EventOutcome fill(std::uint64_t id, std::uint64_t order, std::int64_t q, Time now,
                      Time exchange) {
        Event e{};
        e.available = now;
        e.kind = EventKind::fill;
        e.fill = {id, order, {1, 1, 1}, {q}, {100 * money_scale}, {q * 1000}, exchange, now};
        return dispatch(e);
    }
};
void codec() {
    Event malformed{};
    malformed.kind = EventKind::submit;
    malformed.order.side = static_cast<Side>(255);
    CHECK(!encode_event(malformed));
    malformed.kind = EventKind::observation;
    malformed.observation.stamp.quality = static_cast<Quality>(255);
    CHECK(!encode_event(malformed));
    const auto encoded = encode_config(config());
    CHECK(encoded);
    const auto restored = decode_config(encoded.value.view());
    CHECK(restored);
    const auto again = encode_config(restored.value);
    CHECK(again);
    CHECK(encoded.value.size == again.value.size &&
          std::equal(encoded.value.view().begin(), encoded.value.view().end(),
                     again.value.view().begin()));
    for (std::uint16_t kind = 1; kind <= 21; ++kind) {
        Event e{};
        e.sequence = kind;
        e.available = {100};
        e.kind = static_cast<EventKind>(kind);
        e.observation = quote(1, {100}, true);
        e.order = {3, 1, {1, 1, 1}, Side::sell, {7}, {90}};
        e.fill = {4, 3, {1, 1, 1}, {2}, {100 * money_scale}, {-10}, {95}, {100}};
        e.reference = 3;
        e.exchange = {99};
        const auto a = encode_event(e);
        CHECK(a);
        const auto b = decode_event(a.value.view());
        CHECK(b);
        const auto c = encode_event(b.value);
        CHECK(c && c.value.size == a.value.size);
        CHECK(std::equal(a.value.view().begin(), a.value.view().end(), c.value.view().begin()));
        for (std::size_t n = 0; n < a.value.size; ++n)
            CHECK(!decode_event(a.value.view().first(n)));
        auto corrupt = a.value;
        corrupt.bytes[corrupt.size++] = std::byte{0};
        CHECK(!decode_event(corrupt.view()));
        std::uint64_t slow{};
        for (const auto byte : a.value.view()) {
            slow ^= static_cast<std::uint64_t>(std::to_integer<unsigned>(byte)) << 56;
            for (unsigned bit = 0; bit < 8; ++bit)
                slow = (slow & UINT64_C(0x8000000000000000))
                           ? (slow << 1) ^ UINT64_C(0x42f0e1eba9ea3693)
                           : slow << 1;
        }
        CHECK(crc64(a.value.view()) == slow);
    }
}
void races() {
    Driver d;
    CHECK(d.market(1, {100}, true).decision.target.value == 10);
    CHECK(d.submit(1, 6, {101}).account.pending_buy.value == 6);
    CHECK(d.response(EventKind::transmitted, 1, {102}).unconfirmed_orders == 1);
    CHECK(d.response(EventKind::accepted, 1, {103}, {102}).status == Status::ok);
    CHECK(d.fill(1, 1, 2, {105}, {104}).account.position.value == 2);
    auto cancel = d.response(EventKind::cancel_request, 1, {106});
    CHECK(cancel.cancel_id == 1 && cancel.account.pending_buy.value == 4);
    CHECK(d.response(EventKind::cancel_transmitted, 1, {107}).status == Status::ok);
    CHECK(d.response(EventKind::cancel_rejected, 1, {109}, {108}).status == Status::ok);
    CHECK(d.engine->order(1)->state == OrderState::accepted);
    cancel = d.response(EventKind::cancel_request, 1, {110});
    CHECK(cancel.cancel_id == 2);
    CHECK(d.response(EventKind::cancel_accepted, 2, {115}, {112}).account.pending_buy.value == 0);
    auto late = d.fill(2, 1, 1, {116}, {111});
    CHECK(late.status == Status::ok && late.account.position.value == 3);
    CHECK(late.account.cash.value == config().initial_cash.value - 300 * money_scale - 3000);
    CHECK(d.response(EventKind::accepted, 1, {117}, {102}).status == Status::ok);
    CHECK(d.fill(3, 1, 1, {118}, {113}).status == Status::wrong_state);
    Event duplicate{};
    duplicate.available = {119};
    duplicate.kind = EventKind::fill;
    duplicate.fill = {2, 1, {1, 1, 1}, {1}, {100 * money_scale}, {1000}, {111}, {116}};
    CHECK(d.dispatch(duplicate).status == Status::duplicate);
    duplicate.available = {120};
    duplicate.fill.price.value++;
    CHECK(d.dispatch(duplicate).status == Status::conflict);
    CHECK(d.engine->account().position.value == 3 && d.engine->account().fill_count == 2);
    CHECK(d.response(EventKind::cancel_accepted, 2, {121}, {112}).status == Status::duplicate);
    CHECK(d.response(EventKind::cancel_accepted, 2, {122}, {113}).status == Status::conflict);
    // A full fill can arrive before acceptance, then before cancel response.
    Driver full;
    CHECK(full.market(1, {100}, true).status == Status::ok);
    CHECK(full.submit(1, 6, {101}).status == Status::ok);
    CHECK(full.response(EventKind::cancel_request, 1, {102}).cancel_id == 1);
    CHECK(full.fill(1, 1, 6, {104}, {103}).account.position.value == 6);
    CHECK(full.response(EventKind::accepted, 1, {105}, {102}).status == Status::ok);
    CHECK(full.response(EventKind::cancel_accepted, 1, {106}, {104}).status == Status::ok);
    CHECK(full.engine->account().pending_buy.value == 0);
}
void supervision() {
    auto c = config();
    c.supervision = {{10}, {20}};
    Driver d(c);
    CHECK(d.market(1, {100}, true).status == Status::ok);
    CHECK(d.submit(1, 6, {101}).status == Status::ok);
    CHECK(d.submit(2, 4, {102}).status == Status::ok);
    auto stopped = d.response(EventKind::timer, 0, {125});
    CHECK(stopped.generated_cancels == 2 && stopped.unresolved_cancels == 2);
    CHECK(stopped.account.pending_buy.value == 10 && !stopped.permission.may_increase);
    auto fill = d.fill(1, 1, 2, {126}, {110});
    CHECK(fill.status == Status::ok && fill.account.position.value == 2); // no fresh tick
    CHECK(!fill.equity_fresh && fill.account.pending_buy.value == 8);
    auto fresh = d.market(2, {127}, true);
    CHECK(!fresh.permission.may_increase && fresh.permission.state == OperationalState::recovering);
    std::vector<CancelAttempt> attempts;
    d.engine->for_each_pending_cancel([&](const CancelAttempt& x) { attempts.push_back(x); });
    CHECK(attempts.size() == 2);
    for (const auto& attempt : attempts)
        CHECK(d.response(EventKind::cancel_accepted, attempt.id, {128}, {125}).status ==
              Status::ok);
    CHECK(d.engine->account().pending_buy.value == 0);
    CHECK(d.market(3, {129}).permission.may_increase);
    // An order rejection after a pre-accept cancel releases both reservations.
    Driver rejected(c);
    CHECK(rejected.market(1, {100}, true).status == Status::ok);
    CHECK(rejected.submit(1, 5, {101}).status == Status::ok);
    CHECK(rejected.response(EventKind::cancel_request, 1, {102}).cancel_id == 1);
    CHECK(rejected.response(EventKind::rejected, 1, {103}, {102}).account.pending_buy.value == 0);
}
void envelopes() {
    auto engine = std::make_unique<SessionEngine>(config());
    Event e{};
    e.sequence = 1;
    e.available = {100};
    e.kind = EventKind::observation;
    e.observation = quote(1, {100}, true);
    auto first = engine->apply(e);
    CHECK(first.consumed);
    CHECK(engine->apply(e).status == Status::duplicate && engine->digest() == first.digest);
    auto conflict = e;
    conflict.observation.ask.value++;
    CHECK(engine->apply(conflict).status == Status::conflict && engine->digest() == first.digest);
    auto gap = e;
    gap.sequence = 3;
    CHECK(engine->apply(gap).status == Status::gap);
    Event rollback{};
    rollback.sequence = 2;
    rollback.available = {99};
    CHECK(engine->apply(rollback).status == Status::invalid);
    Event rejected{};
    rejected.sequence = 2;
    rejected.available = {101};
    rejected.kind = EventKind::accepted;
    rejected.reference = 999;
    rejected.exchange = {100};
    CHECK(engine->apply(rejected).status == Status::unknown_order && engine->sequence() == 2);
    // Observations alone never synthesize fills or order commitments.
    for (std::uint64_t i = 3; i < 1000; ++i) {
        Event market{};
        market.sequence = i;
        market.available = {i + 100};
        market.kind = EventKind::observation;
        market.observation = quote(i - 1, market.available);
        CHECK(engine->apply(market).consumed);
    }
    CHECK(engine->account().fill_count == 0 && engine->account().position.value == 0 &&
          engine->account().pending_buy.value == 0);
}
void drawdown_fill() {
    auto c = config();
    c.drawdown_limit = {1};
    Driver d(c);
    CHECK(d.market(1, {100}, true).status == Status::ok);
    CHECK(d.submit(1, 6, {101}).status == Status::ok);
    const auto fill = d.fill(1, 1, 2, {103}, {102});
    CHECK(!fill.permission.may_increase && fill.generated_cancels == 1 &&
          fill.suggested_delta.value == -2);
    CHECK(fill.account.position.value == 2 && fill.account.pending_buy.value == 4);
    CHECK(d.submit(2, 2, {104}, Side::sell).status == Status::ok);
    CHECK(d.engine->order(2)->state == OrderState::submitted); // keep a reducing order
    Event contradiction{};
    contradiction.kind = EventKind::fill;
    contradiction.available = {105};
    contradiction.fill = {1, 1, {1, 1, 1}, {2}, {100 * money_scale + 1}, {2000}, {102}, {103}};
    const auto suspended = d.dispatch(contradiction);
    CHECK(suspended.status == Status::conflict && !suspended.permission.may_reduce);
    CHECK(d.engine->order(2)->state == OrderState::cancel_pending);
    auto extreme = config();
    extreme.forecast.imbalance_coefficient = 1e308;
    Driver numeric(extreme);
    Event first{};
    first.kind = EventKind::observation;
    first.available = {100};
    first.observation = quote(1, {100}, true);
    first.observation.bid_size = {10'000'000'000'100'000};
    first.observation.ask_size = {10'000'000'000'000'000};
    CHECK(numeric.dispatch(first).decision.id == 1);
    const auto failed = numeric.market(2, {101});
    CHECK(failed.status == Status::overflow && failed.decision.id == 0);
    CHECK(numeric.submit(1, 1, {102}).status == Status::invalid);
}
void retention_capacity() {
    Driver d;
    CHECK(d.market(1, {100}, true).status == Status::ok);
    CHECK(d.submit(1, 6, {101}).status == Status::ok);
    for (std::uint64_t n = 0; n < 8192; ++n) {
        const Time now{102 + 2 * n};
        const auto request = d.response(EventKind::cancel_request, 1, now);
        CHECK(request.status == Status::ok && request.cancel_id == n + 1);
        CHECK(d.response(EventKind::cancel_rejected, request.cancel_id, {now.value + 1}, now)
                  .status == Status::ok);
    }
    const auto full = d.response(EventKind::cancel_request, 1, {20'000});
    CHECK(full.status == Status::capacity && full.account.pending_buy.value == 6);
    CHECK(!full.permission.may_increase && !full.permission.may_reduce &&
          full.permission.reason == Status::capacity);
    const auto booked = d.fill(1, 1, 2, {20'001}, {150});
    CHECK(booked.account.position.value == 2 && booked.status == Status::ok &&
          booked.action_status == Status::capacity); // facts still reconcile
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("Expected codec, races, supervision or envelopes");
        const std::string group = argv[1];
        if (group == "codec")
            codec();
        else if (group == "races")
            races();
        else if (group == "supervision")
            supervision();
        else if (group == "capacity")
            retention_capacity();
        else if (group == "drawdown")
            drawdown_fill();
        else if (group == "envelopes")
            envelopes();
        else
            throw std::invalid_argument("Unknown group");
        std::cout << group << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
