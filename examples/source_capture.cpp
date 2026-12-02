#include "../scenarios/native_fixture.hpp"
#include "research/source_report.hpp"
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
void require(bool b, const char* s) {
    if (!b)
        throw std::runtime_error(s);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 4 || argc > 5)
            return 2;
        const std::string mode(argv[1]);
        if (mode != "full" && mode != "prefix" && mode != "perturbed")
            return 2;
        const bool parent = argc == 5 && std::string(argv[4]) == "parent";
        SourceConfig cfg{native_core_config(), native_composer_config()};
        if (parent) {
            cfg.account.tracking.mode = Mode::parent_execution;
            cfg.account.parent.source = 8;
            cfg.account.forecast.imbalance_coefficient = -1;
            cfg.native.hjb.eta_0 = .002;
        }
        auto source = std::make_unique<NativeFixture>();
        auto run = DurableRecordedRuntime::create(argv[2], argv[3], cfg);
        SourceInput input{};
        input.kind = SourceKind::snapshot;
        input.available = {1'000'000'005};
        input.observed = source->latest();
        require(source->snapshot(input.snapshot), "Capture snapshot");
        require(run->append(input).source_status == Status::ok, "Source snapshot apply");
        const auto action = [&](Event e, Time now) {
            SourceInput i{};
            i.kind = SourceKind::action;
            i.available = now;
            i.action = e;
            (void)run->append(i);
            require(run->engine().last_outcome().status == Status::ok, "Source action rejected");
        };
        constexpr auto start = macro_scale_bridge::kWarmupTicks - 1,
                       prefix = macro_scale_bridge::kWarmupTicks + 4,
                       full = macro_scale_bridge::kWarmupTicks + 8;
        const auto count = mode == "prefix" ? prefix : full;
        std::uint64_t order{};
        Time last{};
        std::int64_t ask{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto now =
                UINT64_C(1'000'000'000) +
                (i < start ? i * 1'000'000 : start * 1'000'000 + (i - start) * 1'000'000'000);
            last = {now + 5};
            if (parent && i == start) {
                Event e{};
                e.kind = EventKind::parent_start;
                e.parent = {42,   8, cfg.account.identity, Side::buy, {9}, {now + 8'500'000'000},
                            false};
                action(e, {now + 4});
            }
            input = {};
            input.kind = SourceKind::batch;
            input.available = last;
            input.publish = true;
            const auto offset = mode == "perturbed" && i >= prefix
                                    ? std::int64_t{-2}
                                    : static_cast<std::int64_t>((i / 100) % 5);
            if (i == 0) {
                input.count = 1;
                input.events[0] = source->consume();
            } else {
                input.count = 2;
                input.events[0] = source->replace(true, 9999 + offset, 1000, {now});
                input.events[1] = source->replace(false, 10001 + offset, 100, {now + 1});
            }
            require(run->append(input).source_status == Status::ok, "Source batch rejected");
            ask = (10001 + offset) * 10'000;
            if (i < start)
                require(run->engine().account().fill_count == 0 &&
                            run->engine().last_outcome().suggested_delta.value == 0,
                        "No warmup order");
            if (i >= start && run->engine().last_outcome().suggested_delta.value > 0) {
                Event e{};
                e.kind = EventKind::submit;
                e.order = {++order,
                           run->engine().last_outcome().decision.id,
                           cfg.account.identity,
                           Side::buy,
                           {1},
                           {now + 6},
                           parent ? 42U : 0U};
                action(e, {now + 6});
                e = {};
                e.kind = EventKind::transmitted;
                e.reference = order;
                action(e, {now + 7});
                e.kind = EventKind::accepted;
                e.exchange = {now + 7};
                action(e, {now + 8});
                if (i + 1 != full) {
                    e = {};
                    e.kind = EventKind::fill;
                    e.fill = {order,     order,    cfg.account.identity, {1}, {ask}, {1000},
                              {now + 8}, {now + 9}};
                    action(e, {now + 9});
                }
            }
        }
        if (mode != "prefix") {
            require(run->engine().account().pending_buy.value == 1,
                    "Expected last in-flight child");
            input = {};
            input.kind = SourceKind::timer;
            input.available = {last.value + 20'000'000};
            (void)run->append(input);
            const auto cancel = run->engine().last_outcome().cancel_id;
            Event e{};
            e.kind = EventKind::fill;
            e.fill = {order, order,  cfg.account.identity, {1},
                      {ask}, {1000}, {last.value + 4},     {input.available.value + 1}};
            action(e, {input.available.value + 1});
            e = {};
            e.kind = EventKind::cancel_accepted;
            e.reference = cancel;
            e.exchange = input.available;
            action(e, {input.available.value + 2});
            require(run->engine().account().fill_count == 9, "Nine actual fixture fills");
        }
        source_report(std::cout, run->input_sequence(), run->engine());
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
