#include "../scenarios/risk_native_fixture.hpp"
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
void native(const std::filesystem::path& root, const char* executable, bool paced = false) {
    auto dir = root / (std::string(paced ? "native-paced-risk-" : "native-risk-") +
                       std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    std::cout << "journals=" << dir.string() << '\n';
    for (bool parent : {false}) {
        auto s = dir / (parent ? "parent.source" : "directional.source"),
             a = dir / (parent ? "parent.account" : "directional.account");
        std::uint64_t digest{};
        {
            auto cfg = outbox_config(parent);
            cfg.account.cost_runtime = {
                true, 901, 1, {0}, {UINT64_MAX}, cfg.account.forecast.horizon, {}};
            cfg.account.cost_runtime.model.fee_per_asset = cfg.account.fee_per_asset;
            cfg.account.risk_control = risk_config().risk_control;
            if (paced)
                cfg.account.risk_control.pacing = {true, {1}};
            auto& budget = cfg.account.risk_control.budget;
            budget.identity = cfg.account.identity;
            budget.risk_horizon = cfg.account.forecast.horizon;
            budget.input_ttl = {1'000'000'000'000};
            budget.liquidation_horizon = {5'000'000'000};
            bool published = false;
            auto runtime = DurableRecordedRuntime::create(s, a, cfg);
            auto append = [&](SourceInput i) {
                auto out = runtime->append(i);
                if (!published && i.kind == SourceKind::clocked_batch &&
                    runtime->engine().observation()) {
                    SourceInput u{};
                    u.kind = SourceKind::action;
                    u.available = {i.available.value + 1};
                    u.action.kind = EventKind::risk_update;
                    u.action.risk_update = risk_publication(
                        cfg.account, *runtime->engine().observation(), 0, u.available);
                    service_envelope(u);
                    CHECK(runtime->append(u).source_status == Status::ok);
                    CHECK(runtime->engine().last_outcome().risk_version == 1);
                    published = true;
                }
                return out;
            };
            const auto last = prime_risk_outbox(
                *runtime, [&]() -> const SessionEngine& { return runtime->engine(); }, append);
            CHECK(published);
            auto workspace = std::make_unique<liquidation_schedule::Workspace>();
            const auto original_digest = runtime->engine().digest();
            const auto state = runtime->engine().risk_state();
            CHECK(state.version == 1 && state.sequence == runtime->engine().sequence() &&
                  state.digest == original_digest);
            CHECK(state.model_status == Status::ok && state.native_required &&
                  state.quota_used == runtime->engine().last_outcome().risk_capacity_used);
            CHECK(state.account.pending_buy == runtime->engine().account().pending_buy &&
                  state.safety.permission.may_reduce ==
                      runtime->engine().last_outcome().permission.may_reduce);

            CHECK(runtime->engine().project_liquidation({}, *workspace).status ==
                  Status::unavailable);
            liquidation_schedule::Assumptions assumptions{};
            assumptions.resolve_live = true;
            assumptions.extend_constant_model = true;
            assumptions.resolution_latency = {3};
            const auto projection = runtime->engine().project_liquidation(assumptions, *workspace);
            CHECK(projection.status == Status::ok && projection.completed == 4);
            CHECK(projection.scenarios[1].inventory.value == (paced ? 1 : 2));
            CHECK(projection.scenarios[1].model_renewal_required);
            CHECK(runtime->engine().digest() == original_digest);

            const auto quantity = runtime->engine().account().pending_buy.value;
            CHECK(quantity == (paced ? 1 : 2));
            if (paced) {
                CHECK(runtime->engine().last_outcome().risk_pacing.available.value == 0);
                CHECK(runtime->engine().transmission_status(1, last) == Status::ok);
            }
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
            update.action.kind = EventKind::risk_update;
            update.action.risk_update = risk_publication(
                cfg.account, *runtime->engine().observation(), 1, update.available, {0});
            service_envelope(update);
            CHECK(append(update).source_status == Status::ok);
            CHECK(runtime->engine().last_outcome().risk_version == 2 &&
                  runtime->engine().last_outcome().decision.target.value == 0);
            CHECK(runtime->engine().last_outcome().native.status != Status::ok &&
                  runtime->engine().last_outcome().native_remaining.value == 0);
            CHECK(runtime->engine().account().pending_buy.value == quantity &&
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
            CHECK(runtime->engine().project_liquidation({}, *workspace).status == Status::ok);
            CHECK(runtime->engine().last_outcome().risk_capacity_used.value == quantity);
            const auto closed_state = runtime->engine().risk_state();
            CHECK(closed_state.account.pending_buy.value == 0 &&
                  closed_state.account.position.value == 0 &&
                  closed_state.quota_used.value == quantity);
            CHECK(closed_state.incidents & research::risk_state::native_unusable);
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
        CHECK(r->engine().digest() == digest && r->engine().last_outcome().risk_version == 2 &&
              r->requires_boot());
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "read") {
            auto r = DurableRecordedRuntime::open(argv[2], argv[3]);
            CHECK(r->engine().last_outcome().risk_version == 2 && r->requires_boot());
            const auto state = r->engine().risk_state();
            CHECK(state.publication_version == 2 &&
                  state.quota_used == r->engine().last_outcome().risk_capacity_used &&
                  state.digest == r->engine().digest());
            CHECK(r->engine().account().pending_buy.value == 0 &&
                  r->engine().account().position.value == 0);
        } else if (argc == 3 && std::string_view(argv[1]) == "paced")
            native(argv[2], argv[0], true);
        else if (argc == 3 && std::string_view(argv[1]) == "native")
            native(argv[2], argv[0]);
        else
            throw std::runtime_error("group path");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
