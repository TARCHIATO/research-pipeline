#include "../scenarios/producer_fixture.hpp"
#include "../scenarios/risk_native_fixture.hpp"
#include <fstream>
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
void contract() {
    const auto c = producer_config();
    CHECK(risk_producer::validate(c.risk_producer, c.account) == Status::ok);
    CHECK(risk_producer::validate({}, c.account) == Status::ok);
    for (unsigned n = 0; n < 10; ++n) {
        auto bad = c;
        switch (n) {
        case 0:
            bad.risk_producer.provenance = {};
            break;
        case 1:
            bad.risk_producer.estimator.identity.session++;
            break;
        case 2:
            bad.risk_producer.estimator.risk_horizon.value++;
            break;
        case 3:
            bad.risk_producer.estimator.liquidation_horizon.value++;
            break;
        case 4:
            bad.risk_producer.estimator.ttl.value = UINT64_MAX;
            break;
        case 5:
            bad.account.risk_control.enabled = false;
            break;
        case 6:
            bad.risk_producer.estimator.fee_per_asset = {0};
            break;
        case 7:
            bad.risk_producer.enabled = false;
            break;
        case 8:
            bad.risk_producer.estimator.minimum_returns = 1;
            break;
        default:
            bad.account.quantity_step = {2};
            break;
        }
        CHECK(risk_producer::validate(bad.risk_producer, bad.account) != Status::ok);
        CHECK(!encode_source_config(bad));
        bool rejected = false;
        try {
            RecordedRuntime runtime(bad);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);
    }
}
void codec() {
    auto c = producer_config();
    const auto wire = encode_source_config(c);
    CHECK(wire && wire.value.bytes[0] == std::byte{8});
    const auto back = decode_source_config(wire.value.view());
    CHECK(back && back.value.risk_producer == c.risk_producer);
    c.risk_producer = {};
    const auto legacy = encode_source_config(c);
    CHECK(legacy && legacy.value.bytes[0] == std::byte{7});
    CHECK(wire.value.size == legacy.value.size + 193);
    CHECK(decode_source_config(legacy.value.view()).value.risk_producer == risk_producer::Config{});
    for (auto kind : {SourceKind::risk_restart, SourceKind::risk_sample}) {
        SourceInput i{};
        i.kind = kind;
        i.sequence = 9;
        i.available = {100};
        i.risk_interval_begin = {20};
        i.risk_interval_volume = {34};
        i.risk_volume_complete = true;
        i.clock = {1, 77, 1, {100}, 0, {}};
        auto encoded = encode_source_input(i);
        CHECK(encoded);
        CHECK(encoded.value.size == (kind == SourceKind::risk_sample ? 72U : 55U));
        const auto decoded = decode_source_input(encoded.value.view());
        CHECK(decoded);
        CHECK(decoded.value.kind == kind && decoded.value.sequence == 9);
        CHECK(encode_source_input(decoded.value).value.bytes == encoded.value.bytes);
        for (std::size_t n = 0; n < encoded.value.size; ++n)
            CHECK(!decode_source_input(encoded.value.view().first(n)));
        auto bad = encoded.value;
        bad.bytes[0] = std::byte{7};
        CHECK(!decode_source_input(bad.view()));
        if (kind == SourceKind::risk_sample) {
            bad = encoded.value;
            bad.bytes[37] = std::byte{2};
            CHECK(!decode_source_input(bad.view()));
        }
    }
}
void warm(ProducerFixture& f, bool declared = false) {
    CHECK(f.risk(true).source_status == Status::unavailable);
    CHECK(!f.engine->risk_state().model_available);
    CHECK(f.next(!declared, declared ? Quantity{} : Quantity{10}).source_status ==
          Status::unavailable);
    CHECK(f.next(!declared, declared ? Quantity{} : Quantity{10}).source_status == Status::ok);
    CHECK(f.engine->risk_state().model_available);
}
void flow() {
    ProducerFixture f;
    warm(f);
    CHECK(f.engine->last_outcome().risk_version == 1);
    const auto original = f.engine->risk_state();
    const auto duplicate = f.risk();
    CHECK(duplicate.source_status == Status::duplicate);
    CHECK(f.engine->last_outcome().risk_version == 1);
    CHECK(f.events.back().kind == EventKind::timer);
    CHECK(f.engine->risk_state().inputs == original.inputs);
    CHECK(f.engine->risk_state().model_until == original.model_until);
    for (unsigned n = 0; n < 8; ++n)
        CHECK(f.next().source_status == Status::ok);
    CHECK(f.engine->last_outcome().risk_version == 9);
    const auto state = f.engine->risk_state();
    CHECK(state.inputs.source == 28 && state.inputs.version == 1 && state.publisher == 30);
    CHECK(state.inputs.origin == risk_budget::Origin::causal_estimate);
    CHECK(state.inputs.market_volume.value == 25000);
    CHECK(state.model_provenance[0] == 37 && state.inputs.basis == state.market.stamp);
    // Manual source actions cannot replace the configured automatic authority.
    SourceInput i{};
    i.kind = SourceKind::action;
    i.available = {f.quote_time.value + 2};
    i.action.kind = EventKind::risk_update;
    i.action.risk_update = risk_publication(f.config.account, state.market, 9, i.available, {0});
    CHECK(f.append(i).source_status == Status::incompatible);
    CHECK(f.engine->risk_state().inputs == state.inputs &&
          f.engine->last_outcome().risk_version == 9);
}
void failure() {
    for (unsigned n = 0; n < 4; ++n) {
        ProducerFixture f;
        warm(f);
        if (n == 0)
            CHECK(f.next(false).source_status == Status::unavailable);
        if (n == 1) {
            f.quote_time.value += 1'000'000;
            CHECK(f.next().source_status == Status::gap);
        }
        if (n == 2)
            CHECK(f.next(true, {-1}).source_status == Status::unavailable);
        if (n == 3) {
            auto i = f.inputs.back();
            i.sequence = 0;
            i.available = {f.quote_time.value + 10'000'001};
            CHECK(f.append(i).source_status == Status::stale);
            f.quote_time.value += 10'000'001;
        }
        CHECK(!f.engine->risk_state().model_available);
        CHECK(f.engine->last_outcome().risk_version == 1);
        CHECK(f.engine->last_outcome().native.status != Status::ok);
        CHECK(f.next().source_status != Status::ok);
        CHECK(!f.engine->risk_state().model_available);
    }
}
void restart() {
    ProducerFixture f;
    warm(f);
    CHECK(f.next(false).source_status == Status::unavailable);
    CHECK(f.risk(true).source_status == Status::unavailable);
    CHECK(f.next().source_status == Status::unavailable);
    CHECK(f.next().source_status == Status::ok);
    CHECK(f.engine->last_outcome().risk_version == 2);
    auto i = f.inputs.back();
    i.kind = SourceKind::transition;
    i.available = {f.quote_time.value + 2};
    i.epoch = {};
    i.epoch.next = {1, 2, 1};
    i.next_native = f.config.native;
    CHECK(f.append(i).source_status == Status::incompatible);
    CHECK(f.engine->config().identity == f.config.account.identity);
}
void volume() {
    ProducerFixture declared(false, true);
    warm(declared, true);
    CHECK(declared.engine->risk_state().inputs.market_volume.value == 500);
    CHECK(declared.engine->risk_state().inputs.origin == risk_budget::Origin::declared_scenario);
    CHECK(declared.next(true, {10}).source_status == Status::unavailable);
    CHECK(!declared.engine->risk_state().model_available);
    ProducerFixture zero;
    warm(zero);
    for (unsigned n = 0; n < 4; ++n)
        CHECK(zero.next(true, {}).source_status == Status::ok);
    CHECK(zero.engine->risk_state().inputs.market_volume.value == 0);
    CHECK(zero.engine->last_outcome().suggested_delta.value == 0);
}
void guarded() {
    ProducerFixture f(true);
    warm(f);
    SourceInput i{};
    i.kind = SourceKind::risk_sample;
    i.available = {f.quote_time.value + 2};
    i.risk_interval_begin = {f.quote_time.value - 1'000'000};
    i.risk_interval_volume = {10};
    i.risk_volume_complete = true;
    service_envelope(i);
    i.clock.revision = 2;
    CHECK(f.append(i).source_status == Status::incompatible);
    CHECK(f.runtime->service().phase == ServicePhase::suspended);
    CHECK(!f.runtime->admission(*f.engine, i.available).intent.may_increase);
}
void barrier() {
    ProducerFixture f;
    warm(f);
    SourceInput i{};
    i.kind = SourceKind::snapshot;
    i.available = {f.quote_time.value + 2};
    i.observed = f.owner->latest();
    CHECK(f.owner->snapshot(i.snapshot));
    CHECK(f.append(i).source_status == Status::ok);
    CHECK(!f.engine->risk_state().model_available);
    f.quote_time.value += 1'000'000;
    f.market(true);
    CHECK(f.risk().source_status == Status::wrong_state);
    CHECK(f.risk(true).source_status == Status::unavailable);
    CHECK(f.next().source_status == Status::unavailable);
    CHECK(f.next().source_status == Status::ok);
    CHECK(f.engine->last_outcome().risk_version == 2);
}
void native(const std::filesystem::path& directory, const char* executable) {
    const auto dir = directory / ("native-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto c = producer_config(true);
    c.risk_producer.estimator.sigma_floor = {1'000'000};
    c.risk_producer.estimator.ttl = {20'000'000};
    auto runtime =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", c);
    std::size_t batches{};
    const auto append = [&](SourceInput input) {
        const auto out = runtime->append(input);
        if (input.kind == SourceKind::clocked_batch) {
            ++batches;
            if (batches >= macro_scale_bridge::kWarmupTicks - 12 &&
                batches <= macro_scale_bridge::kWarmupTicks - 10) {
                SourceInput risk{};
                risk.kind = batches == macro_scale_bridge::kWarmupTicks - 12
                                ? SourceKind::risk_restart
                                : SourceKind::risk_sample;
                risk.available = input.available;
                risk.risk_interval_begin = {input.available.value - 1'000'000};
                risk.risk_interval_volume = {10};
                risk.risk_volume_complete = true;
                service_envelope(risk);
                const auto result = runtime->append(risk);
                CHECK(result.source_status == (batches < macro_scale_bridge::kWarmupTicks - 10
                                                   ? Status::unavailable
                                                   : Status::ok));
                if (batches == macro_scale_bridge::kWarmupTicks - 10) {
                    // Refresh native authorization after the model update. This
                    // is still subject to the original cadence and all gates.
                    SourceInput timer{};
                    timer.kind = SourceKind::timer;
                    timer.available = input.available;
                    CHECK(runtime->append(timer).source_status == Status::ok);
                }
            }
        }
        return out;
    };
    const auto last = prime_risk_outbox(
        *runtime, [&]() -> const SessionEngine& { return runtime->engine(); }, append);
    CHECK(runtime->engine().risk_state().model_available);
    CHECK(runtime->engine().last_outcome().risk_version == 1);
    const auto pending = runtime->engine().account().pending_buy;
    CHECK(pending.value > 0);
    const auto command = dispatch_command(runtime->engine(), DispatchKind::order, 1);
    CHECK(command);
    SourceInput prepare{};
    prepare.kind = SourceKind::dispatch;
    prepare.available = {last.value + 1};
    prepare.dispatch.id = 1;
    prepare.dispatch.authority = 12;
    prepare.dispatch.boot = 1;
    prepare.dispatch.kind = DispatchKind::order;
    prepare.dispatch.reference = 1;
    prepare.dispatch.payload_hash = command.value.payload_hash;
    prepare.dispatch.account_sequence = runtime->engine().sequence();
    prepare.dispatch.account_digest = runtime->engine().digest();
    CHECK(runtime->append(prepare).source_status == Status::ok);
    // Missing complete intervals withdraw the model and block the prepared order.
    SourceInput broken{};
    broken.kind = SourceKind::risk_sample;
    broken.available = {last.value + 2};
    broken.risk_interval_begin = {last.value - 1 - 1'000'000};
    broken.risk_interval_volume = {11};
    broken.risk_volume_complete = true;
    service_envelope(broken);
    CHECK(runtime->append(broken).source_status == Status::gap);
    CHECK(!runtime->engine().risk_state().model_available);
    CHECK(runtime->engine().account().pending_buy == pending);
    CHECK(runtime->engine().transmission_status(1, broken.available) != Status::ok);
    const auto digest = runtime->engine().digest();
    runtime.reset();
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(executable, executable, "cold", (dir / "source.journal").c_str(),
              (dir / "account.journal").c_str(), std::to_string(digest).c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    runtime = DurableRecordedRuntime::open(dir / "source.journal", dir / "account.journal");
    CHECK(runtime->requires_boot());
    CHECK(!runtime->admission(broken.available).intent.may_increase);
    CHECK(runtime->engine().account().pending_buy == pending);
    CHECK(runtime->outbox().find(1) != nullptr);
    std::cout << "journals=" << dir.string() << '\n';
}
void write_source(const ProducerFixture& f, const std::filesystem::path& path) {
    auto journal = SourceJournal::create(path, f.config);
    for (const auto& i : f.inputs)
        journal->append(i);
}
void recovery(const std::filesystem::path& dir, const char* executable) {
    std::filesystem::create_directories(dir);
    ProducerFixture f;
    warm(f);
    for (unsigned n = 0; n < 4; ++n)
        CHECK(f.next().source_status == Status::ok);
    const auto source = dir / "source.journal";
    write_source(f, source);
    // Every account-output prefix, including a source commit with no account
    // output.
    for (std::size_t prefix = 0; prefix <= f.events.size(); ++prefix) {
        const auto account = dir / ("prefix-" + std::to_string(prefix) + ".journal");
        {
            auto j = DurableSession::create(account, f.config.account);
            for (std::size_t n = 0; n < prefix; ++n)
                CHECK(j->append(f.events[n]).committed);
        }
        auto r = DurableRecordedRuntime::open(source, account);
        CHECK(r->engine().digest() == f.engine->digest());
        CHECK(r->engine().sequence() == f.events.size());
        CHECK(r->engine().last_outcome().risk_version == 5);
    }
    // Independent process, account absent: regenerate all estimator and native
    // outputs.
    const auto account = dir / "cold.account";
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(executable, executable, "cold", source.c_str(), account.c_str(),
              std::to_string(f.engine->digest()).c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    // Continue after replay without losing the rolling window.
    auto r = DurableRecordedRuntime::open(source, account);
    const auto old = f.inputs.size();
    CHECK(f.next().source_status == Status::ok);
    for (std::size_t n = old; n < f.inputs.size(); ++n)
        CHECK(r->append(f.inputs[n]).source_status == Status::ok);
    CHECK(r->engine().digest() == f.engine->digest());
    CHECK(r->engine().risk_state().inputs == f.engine->risk_state().inputs);
    std::cout << "journals=" << dir << " prefixes=" << f.events.size() - 3 << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2)
            return 2;
        const std::string group = argv[1];
        if (group == "cold" && argc == 5) {
            auto r = DurableRecordedRuntime::open(argv[2], argv[3]);
            CHECK(r->engine().digest() == std::stoull(argv[4]));
            return 0;
        }
        if (group == "contract")
            contract();
        else if (group == "codec")
            codec();
        else if (group == "flow")
            flow();
        else if (group == "failure")
            failure();
        else if (group == "restart")
            restart();
        else if (group == "volume")
            volume();
        else if (group == "guarded")
            guarded();
        else if (group == "barrier")
            barrier();
        else if (group == "native" && argc == 3)
            native(argv[2], argv[0]);
        else if (group == "recovery" && argc == 3)
            recovery(std::filesystem::path(argv[2]) / std::to_string(getpid()), argv[0]);
        else
            return 2;
        std::cout << "checks=" << checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
