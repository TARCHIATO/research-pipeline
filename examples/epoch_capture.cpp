#include "../scenarios/native_fixture.hpp"
#include "research/source_report.hpp"
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
void require(bool b, const char* why) {
    if (!b)
        throw std::runtime_error(why);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        SourceConfig cfg{native_core_config(), native_composer_config()};
        cfg.account.epoch_source = 11;
        cfg.account.accounting.reconciliation_source = 9;
        cfg.account.tracking.mode = Mode::parent_execution;
        cfg.account.parent.source = 8;
        cfg.native.hjb.eta_0 = .002;
        auto run = DurableRecordedRuntime::create(argv[1], argv[2], cfg);
        auto source = std::make_unique<NativeFixture>();
        const auto action = [&](Event e, Time t, Status expected = Status::ok) {
            SourceInput input{};
            input.kind = SourceKind::action;
            input.available = t;
            input.action = e;
            (void)run->append(input);
            const auto out = run->engine().last_outcome();
            require(out.status == expected, "Epoch scenario action status");
            return out;
        };
        const auto snapshot = [&](Time t) {
            SourceInput i{};
            i.kind = SourceKind::snapshot;
            i.available = t;
            i.observed = source->latest();
            require(source->snapshot(i.snapshot), "Epoch capture snapshot");
            require(run->append(i).source_status == Status::ok, "Epoch bootstrap");
        };
        const auto frame = [&](std::size_t i, std::uint64_t now, bool marker) {
            SourceInput input{};
            input.kind = SourceKind::batch;
            input.available = {now + 5};
            input.publish = true;
            if (marker) {
                input.count = 1;
                input.events[0] = source->consume();
            } else {
                input.count = 2;
                const auto offset = static_cast<std::int64_t>((i / 100) % 5);
                input.events[0] = source->replace(true, 9999 + offset, 1000, {now});
                input.events[1] = source->replace(false, 10001 + offset, 100, {now + 1});
            }
            require(run->append(input).source_status == Status::ok, "Epoch frame");
        };
        const auto reconcile = [&](std::uint64_t id, Time t) {
            const auto& core = run->engine();
            const auto a = core.account();
            Event e{};
            e.kind = EventKind::account_reconciliation;
            e.reconciliation = {id,
                                9,
                                cfg.account.identity,
                                a.cash,
                                a.fees,
                                a.financing,
                                a.position,
                                a.fill_count,
                                a.correction_count,
                                a.cash_posting_count,
                                core.borrow_revision(),
                                {t.value - 1},
                                t};
            return action(e, t);
        };
        snapshot({1'000'000'005});
        Event e{};
        e.kind = EventKind::parent_start;
        e.parent = {42,
                    8,
                    cfg.account.identity,
                    Side::buy,
                    {6},
                    {UINT64_C(1'000'000'000) +
                     2 * (macro_scale_bridge::kWarmupTicks - 1) * 1'000'000 + 2'500'000'040},
                    false};
        action(e, {1'000'000'005});
        constexpr auto warmup = macro_scale_bridge::kWarmupTicks;
        std::uint64_t last{};
        for (std::size_t i = 0; i < warmup; ++i) {
            last = UINT64_C(1'000'000'000) + i * 1'000'000;
            frame(i, last, i == 0);
            require(run->engine().account().fill_count == 0, "No pre-ready fill");
        }
        require(run->engine().last_outcome().suggested_delta.value >= 3,
                "Initial parent native quota");
        e = {};
        e.kind = EventKind::submit;
        e.order = {1,
                   run->engine().last_outcome().decision.id,
                   cfg.account.identity,
                   Side::buy,
                   {3},
                   {last + 6},
                   42};
        action(e, {last + 6});
        e = {};
        e.kind = EventKind::fill;
        e.fill = {1, 1, cfg.account.identity, {1}, {100'020'000}, {1000}, {last + 7}, {last + 8}};
        action(e, {last + 8});
        SourceInput next{};
        next.kind = SourceKind::transition;
        next.available = {last + 10};
        next.epoch = {1, 11, cfg.account.identity, cfg.account.identity, {2, 2, 1}, 0};
        next.next_native = cfg.native;
        next.next_native.bridge.source.session_id =
            *lob::domain::SessionId::from_text("DEVREP0009");
        next.next_native.bridge.source.trading_day = lob::domain::TradingDay{20261109};
        next.next_native.bridge.destination = next.next_native.units.identity = {2, 2, 1};
        next.next_native.bridge.tick_size = next.next_native.units.tick = {5000};
        next.next_native.bridge.lot_size = next.next_native.units.lot = {2};
        next.next_native.bridge.price_origin = {20000};
        next.next_native.units.window_ticks = 512;
        require(run->append(next).source_status == Status::ok, "Epoch begin");
        require(run->engine().last_outcome().generated_cancels == 1, "Old child cancellation");
        const auto transition = last + 20;
        source = std::make_unique<NativeFixture>(next.next_native.bridge.source, Time{transition});
        snapshot({transition + 5});
        e = {};
        e.kind = EventKind::fill;
        e.fill = {2,      1,          cfg.account.identity, {1}, {100'020'000},
                  {1000}, {last + 8}, {transition + 6}};
        action(e, {transition + 6});
        e = {};
        e.kind = EventKind::cancel_accepted;
        e.reference = 1;
        e.exchange = {last + 11};
        action(e, {transition + 7});
        require(run->engine().parent().escrow.value == 1, "Unreconciled old child reserve");
        e = {};
        e.kind = EventKind::epoch_commit;
        e.epoch_commit = {1, 11, cfg.account.identity};
        action(e, {transition + 8}, Status::unavailable);
        frame(0, transition + 10, true);
        reconcile(1, {transition + 16});
        e = {};
        e.kind = EventKind::epoch_commit;
        e.epoch_commit = {1, 11, cfg.account.identity};
        action(e, {transition + 17});
        require(!run->engine().last_outcome().permission.may_increase,
                "New M3 warmup still required");
        e = {};
        e.kind = EventKind::fill;
        e.fill = {3,      1,          cfg.account.identity, {1}, {100'020'000},
                  {1000}, {last + 9}, {transition + 18}};
        const auto late = action(e, {transition + 18});
        require(late.action_status == Status::conflict && late.account.position.value == 3,
                "Covered late fill booked and paused");
        for (std::size_t i = 1; i < warmup; ++i) {
            last = transition + 10 + i * 1'000'000;
            frame(i, last, false);
            if (i == 1)
                reconcile(2, {last + 6});
            require(run->engine().account().fill_count == 3, "No new-context warmup fill");
        }
        std::uint64_t order = 1;
        for (std::size_t i = 0; i < 3; ++i) {
            if (i != 0) {
                last += 1'000'000'000;
                frame(warmup + i, last, false);
            }
            require(run->engine().last_outcome().suggested_delta.value >= 1,
                    "New native parent quota");
            e = {};
            e.kind = EventKind::submit;
            e.order = {++order,
                       run->engine().last_outcome().decision.id,
                       cfg.account.identity,
                       Side::buy,
                       {1},
                       {last + 7},
                       42};
            action(e, {last + 7});
            const auto offset =
                static_cast<std::int64_t>(((i == 0 ? warmup - 1 : warmup + i) / 100) % 5);
            e = {};
            e.kind = EventKind::fill;
            e.fill = {order + 2,
                      order,
                      cfg.account.identity,
                      {1},
                      {(10001 + offset) * 10000},
                      {1000},
                      {last + 8},
                      {last + 9}};
            action(e, {last + 9});
        }
        const auto& core = run->engine();
        require(core.parent().phase == ParentPhase::completed && core.parent().executed.value == 6,
                "Parent conserved through epoch");
        require(core.market_identity() == Identity{2, 2, 1} &&
                    core.epoch().phase == EpochPhase::committed,
                "Committed market epoch");
        source_report(std::cout, run->input_sequence(), core);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
