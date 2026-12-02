#include "../scenarios/cost_update_fixture.hpp"
#include "../scenarios/outbox_fixture.hpp"
#include "../scenarios/paired_fixture.hpp"
#include "research/unit_transform.hpp"
#include <cmath>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void native(const std::filesystem::path& root, const char* executable) {
    auto dir = root / ("native-updates-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    std::cout << "journals=" << dir.string() << '\n';
    for (bool parent : {false, true}) {
        auto s = dir / (parent ? "parent.source" : "directional.source"),
             a = dir / (parent ? "parent.account" : "directional.account");
        std::uint64_t digest{};
        {
            auto cfg = outbox_config(parent);
            cfg.account.cost_updates = true;
            cfg.account.cost_runtime = {
                true, 901, 1, {0}, {UINT64_MAX}, parent ? Duration{} : cfg.account.forecast.horizon,
                {}};
            cfg.account.cost_runtime.model.fee_per_asset = cfg.account.fee_per_asset;
            auto runtime = DurableRecordedRuntime::create(s, a, cfg);
            auto append = [&](SourceInput i) { return runtime->append(i); };
            const auto last = prime_outbox(
                *runtime, [&]() -> const SessionEngine& { return runtime->engine(); }, append,
                parent);
            SourceInput prepare{};
            prepare.kind = SourceKind::dispatch;
            prepare.available = {last.value + 1};
            const auto command = dispatch_command(runtime->engine(), DispatchKind::order, 1);
            CHECK(command);
            prepare.dispatch.id = 1;
            prepare.dispatch.authority = 12;
            prepare.dispatch.boot = 1;
            prepare.dispatch.kind = DispatchKind::order;
            prepare.dispatch.reference = 1;
            prepare.dispatch.payload_hash = command.value.payload_hash;
            prepare.dispatch.account_sequence = runtime->engine().sequence();
            prepare.dispatch.account_digest = runtime->engine().digest();
            CHECK(append(prepare).source_status == Status::ok);
            const auto reserve = runtime->engine().account().pending_buy_cash;
            SourceInput update{};
            update.kind = SourceKind::action;
            update.available = {last.value + 2};
            update.action.kind = EventKind::cost_update;
            update.action.cost_update = replacement(cfg.account, 1, update.available, {UINT64_MAX});
            service_envelope(update);
            CHECK(append(update).source_status == Status::ok);
            CHECK(runtime->engine().last_outcome().cost_version == 2 &&
                  runtime->engine().last_outcome().decision.id == 0);
            CHECK(runtime->engine().last_outcome().native.status != Status::ok &&
                  runtime->engine().last_outcome().native_remaining.value == 0);
            CHECK(runtime->engine().account().pending_buy.value == 4 &&
                  runtime->engine().account().pending_buy_cash == reserve);
            CHECK(runtime->engine().transmission_status(1, {last.value + 3}) != Status::ok);
            const auto* attempt = runtime->outbox().find(1);
            CHECK(attempt);
            SourceInput result{};
            result.kind = SourceKind::dispatch;
            result.available = {last.value + 4};
            result.dispatch = {DispatchStage::result,
                               1,
                               12,
                               1,
                               DispatchKind::order,
                               1,
                               attempt->command.payload_hash,
                               attempt->account_sequence,
                               attempt->account_digest,
                               {last.value + 3},
                               {},
                               Handoff::not_sent,
                               Status::stale};
            CHECK(append(result).source_status == Status::conflict);
            CHECK(runtime->outbox().view().uncertain == 1 &&
                  runtime->engine().account().pending_buy_cash == reserve);
            result.available.value++;
            result.dispatch.stage = DispatchStage::resolve;
            result.dispatch.authority = 9;
            CHECK(append(result).source_status == Status::ok);
            result.available.value++;
            result.dispatch.stage = DispatchStage::close;
            result.dispatch.authority = 12;
            CHECK(append(result).source_status == Status::ok);
            CHECK(runtime->engine().account().position.value == 0 &&
                  runtime->engine().account().fees.value == 0);
            CHECK(runtime->engine().account().pending_buy.value == 0);
            if (parent)
                CHECK(runtime->engine().parent().escrow.value == 4);
            digest = runtime->engine().digest();
        }
        const auto pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            execl(executable, executable, "read", s.c_str(), a.c_str(),
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        int status{};
        CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        auto r = DurableRecordedRuntime::open(s, a);
        CHECK(r->engine().digest() == digest && r->engine().cost_runtime().version == 2 &&
              r->requires_boot());
    }
}
void units() {
    for (bool parent : {false, true}) {
        auto c = paired_config(parent);
        c.account.cost_updates = true;
        c.account.cost_runtime = {true,
                                  901,
                                  1,
                                  {0},
                                  {3000},
                                  parent ? Duration{} : c.account.forecast.horizon,
                                  {.001, .002, .003, .004, .0005, .0001, c.account.fee_per_asset}};
        Event e{};
        e.kind = EventKind::cost_update;
        e.cost_update = replacement(c.account, 1, {1000}, {2000});
        for (Rational money : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (Rational quantity : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
                for (unsigned tick : {1U, 2U})
                    for (unsigned lot : {1U, 2U}) {
                        UnitTransform scale{money, quantity, tick, lot};
                        auto cfg = rescale_source_config(c, scale, 777);
                        CHECK(cfg && cfg.value.account.cost_updates);
                        auto x = rescale_event(e, scale);
                        CHECK(x);
                        auto core = std::make_unique<SessionEngine>(cfg.value.account);
                        CHECK(core->valid_config());
                        x.value.sequence = 1;
                        x.value.available = {1000};
                        auto o = core->apply(x.value);
                        CHECK(o.status == Status::ok && o.cost_version == 2);
                        const double factor = (static_cast<double>(money.numerator) /
                                               static_cast<double>(money.denominator)) /
                                              (static_cast<double>(quantity.numerator) /
                                               static_cast<double>(quantity.denominator));
                        CHECK(std::abs(core->cost_runtime().model.buy_entry_extra / factor -
                                       e.cost_update.model.buy_entry_extra) < 1e-12);
                        CHECK(core->cost_runtime().model.fee_per_asset ==
                              cfg.value.account.fee_per_asset);
                        CHECK(o.cost_provenance == e.cost_update.provenance &&
                              core->cost_runtime().horizon == c.account.cost_runtime.horizon);
                    }
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "read") {
            auto r = DurableRecordedRuntime::open(argv[2], argv[3]);
            CHECK(r->engine().cost_runtime().version == 2 && r->requires_boot());
        } else if (argc == 3 && std::string_view(argv[1]) == "native")
            native(argv[2], argv[0]);
        else if (argc == 3 && std::string_view(argv[1]) == "units")
            units();
        else
            throw std::runtime_error("group path");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
