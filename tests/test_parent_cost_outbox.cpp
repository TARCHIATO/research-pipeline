#include "../scenarios/outbox_fixture.hpp"
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
} // namespace
int main() {
    try {
        auto cfg = outbox_config(true);
        const Time last_quote =
            service_local({1000000000 + (macro_scale_bridge::kWarmupTicks - 1) * 1000000});
        cfg.account.cost_runtime = {true, 901, 1, {0}, {last_quote.value + 208}, Duration{}, {}};
        cfg.account.cost_runtime.model.fee_per_asset = cfg.account.fee_per_asset;
        auto wire = encode_source_config(cfg);
        CHECK(wire && wire.value.size == 869);
        auto restored = decode_source_config(wire.value.view());
        CHECK(restored && restored.value.account.cost_runtime.enabled);
        auto core = std::make_unique<SessionEngine>(restored.value.account);
        auto runtime = std::make_unique<RecordedRuntime>(restored.value);
        CHECK(core->valid_config());
        const auto append = [&](SourceInput i) {
            auto w = encode_source_input(i);
            CHECK(w);
            auto d = decode_source_input(w.value.view());
            CHECK(d);
            return runtime->apply(
                d.value, [&]() -> const SessionEngine& { return *core; },
                [&](const Event& e) { return core->apply(e); });
        };
        const auto last =
            prime_outbox(*runtime, [&]() -> const SessionEngine& { return *core; }, append, true);
        CHECK(core->last_outcome().cost_source == 901 &&
              core->last_outcome().cost_status == Status::ok &&
              core->last_outcome().parent_cost.status == Status::ok);
        const auto reserve = core->account().pending_buy_cash;
        CHECK(reserve.value > 0);
        auto prepare = dispatch_prepare(*runtime, *core, {last.value + 1});
        CHECK(append(prepare).source_status == Status::ok);
        const auto* a = runtime->outbox().find(1);
        CHECK(a && a->command.valid_until == cfg.account.cost_runtime.valid_until);
        const auto end = a->command.valid_until;
        CHECK(core->transmission_status(1, {end.value + 1}) == Status::stale);
        SourceInput result{};
        result.kind = SourceKind::dispatch;
        result.available = {end.value + 2};
        result.dispatch = {DispatchStage::result,
                           1,
                           12,
                           1,
                           DispatchKind::order,
                           1,
                           a->command.payload_hash,
                           a->account_sequence,
                           a->account_digest,
                           {end.value + 1},
                           {},
                           Handoff::not_sent,
                           Status::stale};
        CHECK(append(result).source_status == Status::ok);
        CHECK(runtime->outbox().view().not_sent == 1 && !core->delivery(1)->transmitted);
        CHECK(core->last_outcome().cost_status == Status::stale &&
              core->account().pending_buy.value == 4 &&
              core->account().pending_buy_cash == reserve);
        auto close = result;
        close.dispatch.stage = DispatchStage::close;
        close.available.value++;
        CHECK(append(close).source_status == Status::ok);
        CHECK(core->account().pending_buy.value == 0 && core->account().position.value == 0 &&
              core->account().fees.value == 0 && core->parent().mandate.quantity.value == 9 &&
              core->parent().escrow.value == 4);
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
