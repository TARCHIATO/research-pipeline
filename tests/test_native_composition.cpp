#include "../scenarios/native_fixture.hpp"
#include <iostream>
#include <string>
namespace {
using namespace research;
using namespace research::qualification;
unsigned checks{};
void check(bool value, const char* expression, int line) {
    ++checks;
    if (!value)
        throw std::runtime_error(std::string(expression) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
void bootstrap() {
    auto source = std::make_unique<NativeFixture>();
    NativeSnapshot<64> snapshot;
    CHECK(source->snapshot(snapshot));
    CHECK(snapshot.complete() && snapshot.size() == 2);
    NativeBookBridge<64> bridge(native_bridge_config());
    kinetic::pipeline::KineticPipeline<64> m2(kinetic::pde::PdeParameters{});
    CHECK(bridge.bootstrap(m2, snapshot, {1'000'000'005}) == Status::ok);
    CHECK(m2.shadow().activeCount() == 2 && m2.features().bid_depth == 1000 &&
          m2.features().ask_depth == 100);
    CHECK(!bridge.quote(1, source->latest(), {1'000'000'005}));
    const auto marker = source->consume();
    CHECK(bridge.apply(m2, marker, {1'000'000'005}) == Status::ok);
    const auto quote = bridge.quote(1, source->latest(), {1'000'000'005});
    CHECK(quote && quote.value.bid.value == 99'990'000 && quote.value.ask.value == 100'010'000);
    auto bad = snapshot;
    bad.orders[1].order_id = bad.orders[0].order_id;
    CHECK(bridge.bootstrap(m2, bad, {1'000'000'006}) != Status::ok);
    CHECK(m2.shadow().activeCount() == 2 && m2.features().bid_depth == 1000);
    auto durable = native_bridge_config();
    durable.require_durable_commit = true;
    NativeBookBridge<64> strict(durable);
    CHECK(strict.bootstrap(m2, snapshot, {1'000'000'006}) == Status::incompatible);
    NativeSnapshot<1> too_small;
    CHECK(!source->snapshot(too_small) && !too_small.complete());
    // Round lot is directory metadata, not a minimum quantity quantum. The
    // destination may represent single assets and odd quantities exactly.
    auto odd = snapshot;
    odd.instrument.round_lot_size = 100;
    odd.orders[0].quantity = 37;
    NativeBookBridge<64> odd_bridge(native_bridge_config());
    CHECK(odd_bridge.bootstrap(m2, odd, {1'000'000'006}) == Status::ok);
    CHECK(m2.shadow().quantity(odd.orders[0].order_id) == 37);
}
void replace() {
    auto source = std::make_unique<NativeFixture>();
    NativeSnapshot<64> snapshot;
    CHECK(source->snapshot(snapshot));
    NativeBookBridge<64> bridge(native_bridge_config());
    kinetic::pipeline::KineticPipeline<64> m2(kinetic::pde::PdeParameters{});
    CHECK(bridge.bootstrap(m2, snapshot, {1'000'000'005}) == Status::ok);
    CHECK(bridge.apply(m2, source->consume(), {1'000'000'005}) == Status::ok);
    const auto replaced = source->replace(true, 10000, 500, {1'001'000'000});
    CHECK(bridge.apply(m2, replaced, {1'001'000'005}) == Status::ok);
    CHECK(bridge.data_sequence() == 2 && m2.shadow().activeCount() == 2 &&
          m2.shadow().quantity(source->bid_id()) == 500);
    CHECK(m2.grid().massAt(-1) == 0 && m2.grid().massAt(0) == 500 &&
          m2.features().bid_depth == 500);
    const auto reduction = source->cancel(true, 200, {1'002'000'000});
    CHECK(bridge.apply(m2, reduction, {1'002'000'005}) == Status::ok &&
          m2.features().bid_depth == 300);
    const auto bad = source->cancel(true, 10, {1'003'000'000});
    auto excessive = bad;
    excessive.quantity = 301;
    CHECK(bridge.apply(m2, excessive, {1'003'000'005}) == Status::overfill);
    CHECK(m2.features().bid_depth == 300 && bridge.data_sequence() == 3);
    CHECK(bridge.apply(m2, bad, {1'003'000'006}) == Status::overfill);
    NativeSnapshot<64> fresh;
    CHECK(source->snapshot(fresh));
    CHECK(bridge.bootstrap(m2, fresh, {1'003'000'007}) == Status::ok);
    CHECK(bridge.apply(m2, source->consume(), {1'003'000'007}) == Status::ok &&
          m2.features().bid_depth == 290);
    CHECK(bridge.apply(m2, source->erase(false, {1'004'000'000}), {1'004'000'005}) == Status::ok);
    CHECK(!bridge.quote(2, {1'004'000'000}, {1'004'000'005}));
}
void gate() {
    auto core = std::make_unique<SessionEngine>(native_core_config());
    std::uint64_t seq{};
    const auto emit = [&](Event e) {
        e.sequence = ++seq;
        return core->apply(e);
    };
    Event market{};
    market.kind = EventKind::observation;
    market.available = {100};
    market.observation = {{{1, 1, 1}, 1, {100}, {100}, Quality::valid, true},
                          {99'990'000},
                          {100'010'000},
                          {1000},
                          {100}};
    CHECK(emit(market).permission.state == OperationalState::suspended);
    Event vote{};
    vote.kind = EventKind::native_control;
    vote.available = {101};
    vote.native = {1, 6, {1, 1, 1}, 1, 1, 1, {200}, {2}, Status::ok};
    const auto wire = encode_event(vote);
    CHECK(wire);
    const auto decoded = decode_event(wire.value.view());
    CHECK(decoded && decoded.value.native == vote.native);
    CHECK(emit(vote).suggested_delta.value == 2);
    Event submit{};
    submit.kind = EventKind::submit;
    submit.available = {102};
    submit.order = {1, 1, {1, 1, 1}, Side::buy, {3}, {102}};
    CHECK(emit(submit).status == Status::infeasible);
    submit.available = {103};
    submit.order.quantity = {2};
    submit.order.sent = {103};
    const auto accepted = emit(submit);
    CHECK(accepted.status == Status::ok && accepted.native_remaining.value == 0 &&
          accepted.account.pending_buy.value == 2);
    submit.order.id = 2;
    submit.available = {104};
    submit.order.sent = {104};
    submit.order.quantity = {1};
    CHECK(emit(submit).status == Status::infeasible);
    Event tick{};
    tick.kind = EventKind::timer;
    tick.available = {201};
    const auto expired = emit(tick);
    CHECK(expired.permission.reason == Status::stale && expired.generated_cancels == 1);
    Event fill{};
    fill.kind = EventKind::fill;
    fill.available = {202};
    fill.fill = {1, 1, {1, 1, 1}, {1}, {100'010'000}, {1000}, {200}, {202}};
    const auto fact = emit(fill);
    CHECK(fact.status == Status::ok && fact.account.position.value == 1 &&
          fact.account.fill_count == 1);
    vote.available = {203};
    vote.native.id = 2;
    vote.native.source = 6;
    vote.native.based_on_event = seq;
    vote.native.valid_until = {250};
    vote.native.maximum_delta = {1};
    CHECK(emit(vote).status == Status::infeasible);
    vote.native.source = 99;
    vote.native.based_on_event = seq;
    vote.native.valid_until = {250};
    CHECK(emit(vote).status == Status::incompatible);
    CHECK(core->last_outcome().suggested_delta.value == 0);
}
void compose() {
    auto source = std::make_unique<NativeFixture>();
    auto native = std::make_unique<NativeComposer<>>(native_composer_config());
    auto core = std::make_unique<SessionEngine>(native_core_config());
    NativeSnapshot<64> snapshot;
    CHECK(source->snapshot(snapshot));
    CHECK(native->bootstrap(snapshot, source->latest(), {1'000'000'005}) == Status::ok);
    CHECK(native->ingest(source->consume(), {1'000'000'005}) == Status::ok);
    const auto emit = [&](const Event& e) { return core->apply(e); };
    auto publication = native->publish(*core, emit, {1'000'000'005});
    CHECK(publication.outcome.status == Status::ok && !publication.outcome.permission.may_increase);
    constexpr std::size_t count = macro_scale_bridge::kWarmupTicks + 2;
    Event submit{};
    for (std::size_t i = 1; i < count; ++i) {
        const auto now = UINT64_C(1'000'000'000) + i * 1'000'000;
        const auto offset = static_cast<std::int64_t>((i / 100) % 5);
        CHECK(native->ingest(source->replace(true, 9999 + offset, 1000, {now}), {now + 5}) ==
              Status::ok);
        CHECK(native->ingest(source->replace(false, 10001 + offset, 100, {now + 1}), {now + 5}) ==
              Status::ok);
        publication = native->publish(*core, emit, {now + 5});
        CHECK(publication.outcome.status == Status::ok);
        CHECK(publication.outcome.permission.may_increase ==
              (i + 1 >= macro_scale_bridge::kWarmupTicks));
        if (i + 1 == macro_scale_bridge::kWarmupTicks) {
            CHECK(publication.outcome.suggested_delta.value > 0);
            submit.sequence = core->sequence() + 1;
            submit.kind = EventKind::submit;
            submit.available = {now + 6};
            submit.order = {
                1, core->last_outcome().decision.id, {1, 1, 1}, Side::buy, {1}, submit.available};
            CHECK(core->apply(submit).status == Status::ok);
        }
    }
    CHECK(publication.macro_ready && publication.controller_status == Status::ok &&
          publication.outcome.suggested_delta.value == 0);
    CHECK(publication.evidence.return_count == 128 &&
          publication.evidence.end.value - publication.evidence.begin.value == 128'000'000);
    const auto before = core->digest();
    CHECK(native->publish(*core, emit, {source->latest().value + 5}).source_status ==
              Status::duplicate &&
          core->digest() == before);
    auto gap = source->replace(true, 10000, 1000, {source->latest().value + 1'000'000});
    ++gap.kinetic_sequence;
    CHECK(native->ingest_checked(gap, {source->latest().value + 5}, *core, emit) == Status::gap);
    CHECK(core->last_outcome().native.status == Status::gap &&
          !core->last_outcome().permission.may_increase &&
          core->last_outcome().unresolved_cancels == 1);
    const Time expired{source->latest().value + 20'000'001};
    const auto stale = native->timer(*core, emit, expired);
    CHECK(stale.controller_status == Status::stale && !stale.outcome.permission.may_increase &&
          stale.outcome.unresolved_cancels == 1);
    Event fill{};
    fill.sequence = core->sequence() + 1;
    fill.kind = EventKind::fill;
    fill.available = {expired.value + 1};
    fill.fill = {
        1, 1, {1, 1, 1}, {1}, {100'010'000}, {1000}, {submit.available.value + 1}, fill.available};
    CHECK(core->apply(fill).account.position.value == 1);
}
void faults() {
    auto source = std::make_unique<NativeFixture>();
    auto native = std::make_unique<NativeComposer<>>(native_composer_config());
    auto core = std::make_unique<SessionEngine>(native_core_config());
    NativeSnapshot<64> snapshot;
    CHECK(source->snapshot(snapshot));
    CHECK(native->bootstrap(snapshot, source->latest(), {1'000'000'005}) == Status::ok);
    CHECK(native->ingest(source->consume(), {1'000'000'005}) == Status::ok);
    bool propagated = false;
    try {
        const auto fail = [&](const Event& e) -> EventOutcome {
            if (e.kind == EventKind::native_control)
                throw std::runtime_error("simulated publisher IO failure");
            return core->apply(e);
        };
        (void)native->publish(*core, fail, {1'000'000'005});
    } catch (const std::runtime_error&) {
        propagated = true;
    }
    CHECK(propagated && core->sequence() == 1 && !core->last_outcome().permission.may_increase);
    const auto emit = [&](const Event& e) { return core->apply(e); };
    const auto changed = source->replace(true, 9999, 1000, {1'001'000'000});
    CHECK(native->ingest_checked(changed, {1'001'000'005}, *core, emit) == Status::ok);
    const auto incomplete = native->timer(*core, emit, {1'001'000'006});
    CHECK(incomplete.controller_status == Status::unavailable &&
          incomplete.outcome.native.maximum_delta.value == 0);
    auto wrong = native_core_config();
    wrong.native_control.source = 99;
    auto other = std::make_unique<SessionEngine>(wrong);
    CHECK(native->publish(*other, emit, {1'001'000'007}).controller_status == Status::incompatible);
    CHECK(other->sequence() == 0);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group(argv[1]);
        if (group == "bootstrap")
            bootstrap();
        else if (group == "replace")
            replace();
        else if (group == "gate")
            gate();
        else if (group == "compose")
            compose();
        else if (group == "faults")
            faults();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
