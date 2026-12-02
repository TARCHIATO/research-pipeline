#include "../scenarios/history_fixture.hpp"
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
    auto c = history_config();
    CHECK(valid_risk_runtime(c));
    auto core = std::make_unique<SessionEngine>(c);
    CHECK(core->valid_config());
    const auto v = core->risk_publications();
    CHECK(v.status == Status::ok && v.policy == RiskHistoryPolicy::rolling_window &&
          v.retained == 0 && v.oldest == 0 && v.newest == 0 && !v.full && !v.exhausted);
    for (auto policy : {static_cast<RiskHistoryPolicy>(2), static_cast<RiskHistoryPolicy>(255)}) {
        c.risk_control.history = policy;
        CHECK(!valid_risk_runtime(c) && !encode_config(c));
        auto invalid = std::make_unique<SessionEngine>(c);
        CHECK(!invalid->valid_config());
    }
    c = history_config();
    c.risk_control.enabled = false;
    CHECK(!valid_risk_runtime(c));
    auto plain = std::make_unique<SessionEngine>(PipelineConfig{});
    CHECK(plain->risk_publications().status == Status::unsupported);
}
void codec() {
    for (bool pacing : {false, true}) {
        const auto c = history_config(true, pacing);
        const auto w = encode_config(c);
        CHECK(w);
        CHECK(w.value.bytes[0] == std::byte{17} && w.value.size == (pacing ? 649U : 641U));
        const auto back = decode_config(w.value.view());
        CHECK(back);
        CHECK(back.value.risk_control.history == RiskHistoryPolicy::rolling_window);
        CHECK(back.value.risk_control.pacing == c.risk_control.pacing);
        CHECK(encode_config(back.value).value.bytes == w.value.bytes);
        for (std::size_t n = 0; n < w.value.size; ++n)
            CHECK(!decode_config(w.value.view().first(n)));
        for (auto byte : {0U, 2U, 255U}) {
            auto corrupt = w.value;
            corrupt.bytes[639] = static_cast<std::byte>(byte);
            CHECK(!decode_config(corrupt.view()));
        }
        auto corrupt = w.value;
        corrupt.bytes[640] = std::byte{2};
        CHECK(!decode_config(corrupt.view()));
        if (pacing) {
            corrupt = w.value;
            corrupt.bytes[640] = std::byte{0};
            CHECK(!decode_config(corrupt.view()));
        }
        auto source = producer_config();
        source.account = c;
        auto& estimator = source.risk_producer.estimator;
        estimator.risk_horizon = c.risk_control.budget.risk_horizon;
        estimator.liquidation_horizon = c.risk_control.budget.liquidation_horizon;
        estimator.ttl = c.risk_control.budget.input_ttl;
        const auto sw = encode_source_config(source);
        CHECK(sw);
        CHECK(decode_source_config(sw.value.view()).value.account.risk_control.history ==
              RiskHistoryPolicy::rolling_window);
        const auto legacy = encode_config(history_config(false, pacing));
        CHECK(legacy && legacy.value.size == (pacing ? 647U : 639U));
        CHECK(legacy.value.bytes[0] == (pacing ? std::byte{16} : std::byte{15}));
    }
}
void boundary() {
    auto history = std::make_unique<risk_publications::History>();
    const auto p = RiskHistoryPolicy::rolling_window;
    RiskUpdate u{};
    CHECK(!history->insert(u, p));
    u.version = UINT64_MAX;
    CHECK(!history->insert(u, p));
    CHECK(history->find(0) == nullptr && history->find(UINT64_MAX) == nullptr);
    u.version = 1;
    u.expected_version = 1;
    CHECK(!history->insert(u, p));
    for (std::uint64_t v = 1; v <= 8193; ++v) {
        u.version = v;
        u.expected_version = v - 1;
        u.source = 30;
        u.inputs.sigma_h = {static_cast<std::int64_t>(v)};
        CHECK(history->insert(u, p));
        CHECK(history->find(v) && *history->find(v) == u);
        const auto s = history->view(p);
        const auto size = std::min<std::uint64_t>(v, 1024);
        CHECK(s.newest == v && s.oldest == v - size + 1 && s.retained == size &&
              s.forgotten_through == v - size && !s.exhausted && s.full == (v >= 1024));
        if (v > 1024)
            CHECK(history->find(v - 1024) == nullptr);
        CHECK(history->find(v + 1024) == nullptr);
    }
}
void legacy() {
    RiskDriver d(history_config(false));
    d.market(Status::unavailable);
    RiskUpdate first{};
    for (unsigned n = 0; n < 1024; ++n) {
        d.update();
        if (n == 0)
            first = d.last.risk_update;
    }
    const auto state = d.core().risk_publications();
    CHECK(state.full && state.exhausted && state.oldest == 1 && state.newest == 1024 &&
          state.forgotten_through == 0);
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = first;
    CHECK(d.emit(e, Status::duplicate).risk_version == 1024);
    CHECK(d.update({1000}, Status::capacity).risk_version == 1024);
    CHECK(!d.core().risk_state().model_available);
    CHECK(d.emit(e, Status::duplicate).risk_version == 1024);
    CHECK(!d.core().risk_state().model_available);
}
void duplicates() {
    RiskDriver d(history_config());
    d.market(Status::unavailable);
    RiskUpdate saved{};
    for (unsigned n = 0; n < 2048; ++n) {
        d.update();
        if (n == 1024)
            saved = d.last.risk_update;
    }
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = saved;
    CHECK(d.emit(e, Status::duplicate).risk_version == 2048);
    CHECK(d.core().risk_state().model_available);
    e.risk_update.inputs.market_volume.value++;
    CHECK(d.emit(e, Status::conflict).risk_version == 2048);
    CHECK(!d.core().risk_state().model_available);
    e.risk_update = saved;
    d.emit(e, Status::duplicate);
    CHECK(!d.core().risk_state().model_available);
    CHECK(d.update().risk_version == 2049);
    CHECK(d.emit(e, Status::stale).risk_version == 2049); // oldest boundary just moved
    CHECK(!d.core().risk_state().model_available);
}
void eviction() {
    RiskDriver d(history_config());
    d.market(Status::unavailable);
    std::array<RiskUpdate, 2> oldest{};
    for (unsigned n = 0; n < 1025; ++n) {
        d.update();
        if (n < 2)
            oldest[n] = d.last.risk_update;
    }
    CHECK(d.core().risk_publications().oldest == 2);
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = oldest[0];
    d.emit(e, Status::stale);
    CHECK(!d.core().risk_state().model_available);
    e.risk_update.inputs.sigma_h.value++;
    d.emit(e, Status::stale);
    e.risk_update = oldest[1];
    d.emit(e, Status::duplicate);
    CHECK(!d.core().risk_state().model_available);
    CHECK(d.update().risk_version == 1026);
    const auto digest = d.core().digest();
    const auto view = d.core().risk_publications();
    CHECK(view.oldest == 3 && view.forgotten_through == 2 && d.core().digest() == digest);
}
void runtime() {
    RiskDriver d(history_config());
    d.market(Status::unavailable);
    for (unsigned n = 0; n < 4096; ++n) {
        const auto out = d.update();
        const auto h = d.core().risk_publications();
        CHECK(out.risk_version == n + 1 && h.newest == n + 1 &&
              h.retained == std::min(n + 1, 1024U));
        CHECK(d.core().account().cash == d.config.initial_cash &&
              d.core().account().position.value == 0);
    }
    CHECK(d.core().risk_publications().forgotten_through == 3072 &&
          d.core().risk_state().model_available);
}
void financial() {
    RiskDriver d(history_config(true, true));
    d.market(Status::unavailable);
    d.update();
    const auto first = d.last.risk_update;
    d.submit(1, 1);
    const auto original = d.core().account();
    for (unsigned n = 1; n < 1025; ++n)
        d.update();
    const auto before = d.core().last_outcome();
    CHECK(before.risk_version == 1025 && before.risk_capacity_used.value == 1 &&
          d.core().account().pending_buy.value == 1);
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = first;
    const auto out = d.emit(e, Status::stale);
    CHECK(out.risk_version == 1025 && out.risk_capacity_used.value == 1);
    CHECK(d.core().account().cash == original.cash &&
          d.core().account().pending_buy_cash == original.pending_buy_cash);
    CHECK(!d.core().risk_state().model_available && out.risk_pacing.available.value == 0);
    CHECK(d.core().transmission_status(1, {d.time}) != Status::ok);
    e = {};
    e.kind = EventKind::fill;
    e.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {d.time}, {d.time + 1}};
    const auto filled = d.emit(e);
    CHECK(filled.account.position.value == 1 && filled.account.pending_buy.value == 0 &&
          filled.risk_capacity_used.value == 1);
    CHECK(filled.account.cash.value == d.config.initial_cash.value - d.quote.ask.value - 100);
}
void recovery(const std::filesystem::path& dir, const char* executable) {
    std::filesystem::create_directories(dir);
    const auto path = dir / "account.journal";
    std::uint64_t digest{};
    RiskUpdate first{};
    {
        RiskDriver d(history_config(), path);
        d.market(Status::unavailable);
        for (unsigned n = 0; n < 3073; ++n) {
            d.update();
            if (n == 0)
                first = d.last.risk_update;
        }
        Event e{};
        e.kind = EventKind::risk_update;
        e.risk_update = first;
        d.emit(e, Status::stale);
        digest = d.core().digest();
    }
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(executable, executable, "cold", path.c_str(), std::to_string(digest).c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    auto resumed = DurableSession::open(path);
    const auto h = resumed->engine().risk_publications();
    CHECK(h.newest == 3073 && h.oldest == 2050 && h.forgotten_through == 2049 && !h.exhausted);
    Event e{};
    e.kind = EventKind::risk_update;
    e.sequence = resumed->engine().sequence() + 1;
    e.available = {resumed->engine().now().value + 1};
    e.risk_update = risk_publication(resumed->engine().config(), *resumed->engine().observation(),
                                     3073, e.available);
    CHECK(resumed->append(e).outcome.risk_version == 3074);
    CHECK(resumed->engine().risk_state().model_available);
    std::cout << "journals=" << dir.string() << '\n';
}
void producer(const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    auto f = history_producer(true);
    CHECK(f->risk(true).source_status == Status::unavailable);
    CHECK(f->next().source_status == Status::unavailable);
    for (unsigned n = 0; n < 2050; ++n)
        CHECK(f->next().source_status == Status::ok);
    CHECK(f->engine->last_outcome().risk_version == 2050);
    auto r =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", f->config);
    for (const auto& input : f->inputs)
        (void)r->append(input);
    CHECK(r->engine().digest() == f->engine->digest());
    r.reset();
    auto cold = DurableRecordedRuntime::open(dir / "source.journal", dir / "cold.account");
    CHECK(cold->engine().digest() == f->engine->digest());
    CHECK(cold->engine().risk_publications().oldest == 1027 &&
          !cold->engine().risk_publications().exhausted);
    const auto old = f->inputs.size();
    CHECK(f->next().source_status == Status::ok);
    for (std::size_t n = old; n < f->inputs.size(); ++n)
        CHECK(cold->append(f->inputs[n]).source_status == Status::ok);
    CHECK(cold->engine().digest() == f->engine->digest());
    CHECK(cold->engine().last_outcome().risk_version == 2051);
    const auto expected_digest = cold->engine().digest();
    cold.reset();
    std::vector<Event> events;
    std::vector<std::uint64_t> stops;
    {
        auto journal = DurableSession::open(dir / "cold.account");
        std::uint64_t cursor{};
        while (true) {
            const auto read = journal->read_event(cursor);
            if (!read) {
                CHECK(read.status == Status::unavailable);
                break;
            }
            events.push_back(read.value);
            const auto& event = read.value;
            if (event.kind == EventKind::risk_update && event.risk_update.inputs.source &&
                (event.risk_update.version == 1024 || event.risk_update.version == 1025 ||
                 event.risk_update.version == 2048 || event.risk_update.version == 2050)) {
                stops.push_back(event.sequence - 1);
                stops.push_back(event.sequence);
            }
        }
    }
    CHECK(stops.size() == 8);
    for (const auto stop : stops) {
        const auto account = dir / ("prefix-" + std::to_string(stop) + ".journal");
        {
            auto prefix = DurableSession::create(account, f->config.account);
            for (std::size_t n = 0; n < stop; ++n)
                CHECK(prefix->append(events[n]).committed);
        }
        auto repaired = DurableRecordedRuntime::open(dir / "source.journal", account);
        CHECK(repaired->engine().digest() == expected_digest);
        CHECK(repaired->engine().risk_publications().oldest == 1028);
        CHECK(repaired->engine().last_outcome().risk_version == 2051);
    }
    std::cout << "journals=" << dir.string() << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2)
            return 2;
        const std::string group = argv[1];
        if (group == "cold" && argc == 4) {
            auto r = DurableSession::open(argv[2]);
            CHECK(r->engine().digest() == std::stoull(argv[3]));
            CHECK(!r->engine().risk_state().model_available);
            return 0;
        }
        if (group == "contract")
            contract();
        else if (group == "codec")
            codec();
        else if (group == "boundary")
            boundary();
        else if (group == "legacy")
            legacy();
        else if (group == "duplicates")
            duplicates();
        else if (group == "eviction")
            eviction();
        else if (group == "runtime")
            runtime();
        else if (group == "financial")
            financial();
        else if (group == "recovery" && argc == 3)
            recovery(std::filesystem::path(argv[2]) / ("recovery-" + std::to_string(getpid())),
                     argv[0]);
        else if (group == "producer" && argc == 3)
            producer(std::filesystem::path(argv[2]) / ("producer-" + std::to_string(getpid())));
        else
            return 2;
        std::cout << "checks=" << checks << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
