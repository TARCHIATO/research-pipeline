#include "../scenarios/native_fixture.hpp"
#include "research/build.hpp"
#include "research/journal.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
PipelineConfig parent_config() {
    auto c = native_core_config();
    c.tracking.mode = Mode::parent_execution;
    c.parent = {8, {250'000'000}, true};
    c.forecast.imbalance_coefficient = -1.0;
    return c;
}
NativeComposerConfig parent_composer_config() {
    auto c = native_composer_config();
    c.hjb.eta_0 = .002;
    return c;
}
constexpr std::size_t start = macro_scale_bridge::kWarmupTicks - 1;
constexpr std::size_t prefix_count = macro_scale_bridge::kWarmupTicks + 4,
                      full_count = macro_scale_bridge::kWarmupTicks + 8;
class Sink final {
  public:
    std::unique_ptr<SessionEngine> memory = std::make_unique<SessionEngine>(parent_config());
    std::unique_ptr<DurableSession> durable{};
    std::ofstream csv{};
    bool trace{};
    std::int64_t bid{}, ask{};
    explicit Sink(const char* path) {
        if (path) {
            csv.open(path);
            if (!csv)
                throw std::runtime_error("Cannot open native trace");
            csv << "sequence,kind,time_ns,market_sequence,bid_micro,ask_micro,decision_id,target,"
                   "state,reason,suggested,native_status,native_remaining,position,cash_micro,fees_"
                   "micro,pending_buy,pending_sell,generated_cancels,digest,order_id,quantity,fill_"
                   "price,fill_fee,vote_delta,based_on_event,valid_until,parent_id,parent_executed,"
                   "parent_live,parent_escrow,parent_on_time,parent_available,parent_phase,"
                   "deadline_ns\n";
        }
    }
    const SessionEngine& core() const {
        return durable ? durable->engine() : *memory;
    }
    EventOutcome emit(const Event& e) {
        const auto out = durable ? durable->append(e).outcome : memory->apply(e);
        if (!out.consumed || out.status != Status::ok)
            throw std::runtime_error("Native scenario rejected event " +
                                     std::to_string(e.sequence) + " kind " +
                                     std::to_string(static_cast<unsigned>(e.kind)) + " status " +
                                     std::to_string(static_cast<unsigned>(out.status)));
        if (e.kind == EventKind::observation) {
            bid = e.observation.bid.value;
            ask = e.observation.ask.value;
        }
        if (trace && csv.is_open()) {
            csv << out.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
                << ',' << out.decision.basis.sequence << ',' << bid << ',' << ask << ','
                << out.decision.id << ',' << out.decision.target.value << ','
                << static_cast<unsigned>(out.permission.state) << ','
                << static_cast<unsigned>(out.permission.reason) << ',' << out.suggested_delta.value
                << ',' << static_cast<unsigned>(out.native.status) << ','
                << out.native_remaining.value << ',' << out.account.position.value << ','
                << out.account.cash.value << ',' << out.account.fees.value << ','
                << out.account.pending_buy.value << ',' << out.account.pending_sell.value << ','
                << out.generated_cancels << ',' << out.digest << ','
                << (e.kind == EventKind::submit ? e.order.id
                    : e.kind == EventKind::fill ? e.fill.order_id
                                                : e.reference)
                << ','
                << (e.kind == EventKind::submit ? e.order.quantity.value
                    : e.kind == EventKind::fill ? e.fill.quantity.value
                                                : 0)
                << ',' << e.fill.price.value << ',' << e.fill.fees.value << ','
                << e.native.maximum_delta.value << ',' << e.native.based_on_event << ','
                << e.native.valid_until.value << ',' << out.parent.mandate.id << ','
                << out.parent.executed.value << ',' << out.parent.live.value << ','
                << out.parent.escrow.value << ',' << out.parent.on_time.value << ','
                << out.parent.available.value << ',' << static_cast<unsigned>(out.parent.phase)
                << ',' << out.parent.mandate.deadline.value << '\n';
        }
        return out;
    }
};
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 3 || argc > 4)
            return 2;
        const std::string mode(argv[1]);
        if (mode != "full" && mode != "prefix" && mode != "resume" && mode != "perturbed")
            return 2;
        const std::filesystem::path journal(argv[2]);
        Sink sink(argc == 4 ? argv[3] : nullptr);
        auto source = std::make_unique<NativeFixture>();
        auto native = std::make_unique<NativeComposer<>>(parent_composer_config());
        NativeSnapshot<64> snapshot;
        require(source->snapshot(snapshot), "Native snapshot capture");
        require(native->bootstrap(snapshot, source->latest(), {1'000'000'005}) == Status::ok,
                "Native bootstrap");
        require(native->ingest(source->consume(), {1'000'000'005}) == Status::ok,
                "Snapshot marker");
        const auto emit = [&](const Event& e) { return sink.emit(e); };
        const auto action = [&](Event e) {
            e.sequence = sink.core().sequence() + 1;
            return sink.emit(e);
        };
        std::uint64_t order_id{};
        Time last{};
        NativePublication latest{};
        const auto count = mode == "prefix" ? prefix_count : full_count;
        for (std::size_t i = 0; i < count; ++i) {
            const auto now =
                UINT64_C(1'000'000'000) +
                (i < start ? i * 1'000'000 : start * 1'000'000 + (i - start) * 1'000'000'000);
            last = {now + 5};
            if (i > 0) {
                const auto offset = mode == "perturbed" && i >= prefix_count
                                        ? std::int64_t{-2}
                                        : static_cast<std::int64_t>((i / 100) % 5);
                require(native->ingest_checked(source->replace(true, 9999 + offset, 1000, {now}),
                                               last, sink.core(), emit) == Status::ok,
                        "Native bid replace");
                require(
                    native->ingest_checked(source->replace(false, 10001 + offset, 100, {now + 1}),
                                           last, sink.core(), emit) == Status::ok,
                    "Native ask replace");
            }
            // Source warmup is causal and contains no fills/orders. The live
            // accounting session begins at the first native READY observation.
            if (i == start) {
                sink.memory = std::make_unique<SessionEngine>(parent_config());
                if (mode != "resume")
                    sink.durable = DurableSession::create(journal, parent_config());
                sink.trace = mode != "resume";
                Event mandate{};
                mandate.kind = EventKind::parent_start;
                mandate.available = last;
                mandate.parent = {42, 8, {1, 1, 1}, Side::buy, {9}, {now + 8'500'000'000}, false};
                require(action(mandate).status == Status::ok, "Parent mandate accepted");
            }
            latest = native->publish(sink.core(), emit, last);
            require(latest.outcome.status == Status::ok, "Native publication");
            if (i >= start) {
                require(latest.macro_ready && latest.controller_status == Status::ok,
                        "M3 and M5 must be ready");
                if (i + 1 == full_count) {
                    const auto remaining_seconds =
                        seconds({sink.core().parent().mandate.deadline.value - last.value});
                    require(
                        std::abs(latest.rate) * remaining_seconds < 1 &&
                            latest.outcome.suggested_delta.value == 1,
                        "Final fractional HJB quantity must be rounded to one authorized asset");
                }
                if (latest.outcome.suggested_delta.value > 0) {
                    Event e{};
                    e.kind = EventKind::submit;
                    e.available = {now + 6};
                    e.order = {++order_id, sink.core().last_outcome().decision.id,
                               {1, 1, 1},  Side::buy,
                               {1},        e.available,
                               42};
                    action(e);
                    e = {};
                    e.kind = EventKind::transmitted;
                    e.reference = order_id;
                    e.available = {now + 7};
                    action(e);
                    e.kind = EventKind::accepted;
                    e.available = {now + 8};
                    e.exchange = {now + 7};
                    action(e);
                    if (i + 1 != full_count) {
                        e = {};
                        e.kind = EventKind::fill;
                        e.available = {now + 9};
                        e.fill = {order_id,   order_id, {1, 1, 1}, {1},
                                  {sink.ask}, {1000},   {now + 8}, e.available};
                        action(e);
                    }
                }
            }
            if (mode == "resume" && i + 1 == prefix_count) {
                auto recovered = DurableSession::open(journal);
                require(recovered->engine().digest() == sink.core().digest(),
                        "Rebuilt native/accounting prefix differs from journal");
                require(recovered->engine().sequence() == sink.core().sequence(),
                        "Prefix sequence differs");
                sink.durable = std::move(recovered);
                sink.memory.reset();
                sink.trace = true;
            }
        }
        if (mode != "prefix") {
            const auto pending = sink.core().account().pending_buy.value;
            require(pending == 1, "Scenario must leave one authorized order in flight");
            require(sink.core().parent().executed.value == 8, "Final parent closing lot");
            const Time expired{last.value + 20'000'000};
            const auto stopped = native->timer(sink.core(), emit, expired);
            require(stopped.outcome.unresolved_cancels == 1,
                    "Expired producer must request cancellation");
            Event e{};
            e.kind = EventKind::fill;
            e.available = {expired.value + 1};
            e.fill = {order_id,   order_id, {1, 1, 1},        {1},
                      {sink.ask}, {1000},   {last.value + 4}, e.available};
            action(e);
            e = {};
            e.kind = EventKind::cancel_accepted;
            e.reference = stopped.outcome.cancel_id;
            e.available = {expired.value + 2};
            e.exchange = expired;
            action(e);
        }
        if (sink.csv.is_open()) {
            sink.csv.flush();
            require(sink.csv.good(), "Native trace write failed");
        }
        const auto& core = sink.core();
        const auto& out = core.last_outcome();
        std::cout << "{\n  \"source_hash\":\"" << source_hash << "\",\n  \"build_contract_hash\":\""
                  << build_contract_hash << "\",\n  \"schema\":" << event_schema_version
                  << ",\n  \"source_warmup_observations\":" << start
                  << ",\n  \"sequence\":" << core.sequence() << ",\n  \"digest\":" << core.digest()
                  << ",\n  \"cash_micro\":" << out.account.cash.value
                  << ",\n  \"position\":" << out.account.position.value
                  << ",\n  \"fees_micro\":" << out.account.fees.value
                  << ",\n  \"fill_count\":" << out.account.fill_count
                  << ",\n  \"pending_buy\":" << out.account.pending_buy.value
                  << ",\n  \"unresolved_cancels\":" << out.unresolved_cancels
                  << ",\n  \"permission\":" << static_cast<unsigned>(out.permission.state)
                  << ",\n  \"native_reason\":" << static_cast<unsigned>(out.native.status)
                  << ",\n  \"parent_id\":" << core.parent().mandate.id
                  << ",\n  \"parent_executed\":" << core.parent().executed.value
                  << ",\n  \"parent_phase\":" << static_cast<unsigned>(core.parent().phase)
                  << ",\n  \"deadline_met\":" << (core.parent().deadline_met ? "true" : "false")
                  << "\n}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
