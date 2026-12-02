#include "../scenarios/cost_update_fixture.hpp"
#include "research/source_journal.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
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
void codec() {
    for (bool parent : {false, true}) {
        auto c = updating_cost_config(parent);
        auto w = encode_config(c);
        CHECK(w && w.value.size == 474);
        CHECK(w.value.bytes[0] == static_cast<std::byte>(parent ? 13 : 12));
        auto back = decode_config(w.value.view());
        CHECK(back && back.value.cost_updates);
        CHECK(encode_config(back.value).value.bytes == w.value.bytes);
        Event e{};
        e.kind = EventKind::cost_update;
        e.sequence = 1;
        e.available = {1000};
        e.cost_update = replacement(c, 1, {999}, {2000});
        auto b = encode_event(e);
        CHECK(b && b.value.size == 186 && b.value.bytes[0] == std::byte{10});
        auto d = decode_event(b.value.view());
        CHECK(d && d.value == e);
        for (std::size_t n = 0; n < b.value.size; ++n)
            CHECK(!decode_event(b.value.view().first(n)));
        auto wrong = b.value;
        wrong.bytes[0] = std::byte{9};
        CHECK(!decode_event(wrong.view()));
        e.kind = EventKind::timer;
        auto old = encode_event(e);
        CHECK(old.value.bytes[0] == std::byte{9});
        wrong = old.value;
        wrong.bytes[0] = std::byte{10};
        CHECK(!decode_event(wrong.view()));
        SourceInput i{};
        i.kind = SourceKind::action;
        i.available = {1000};
        i.action = d.value;
        auto sw = encode_source_input(i);
        CHECK(sw);
        auto si = decode_source_input(sw.value.view());
        CHECK(si && si.value.action.cost_update == e.cost_update &&
              si.value.action.kind == EventKind::cost_update);
        c.cost_runtime = {};
        CHECK(!encode_config(c));
    }
    Pipeline p(updating_cost_config());
    CHECK(p.terminal_fault() == Status::unsupported);
}
void rejection() {
    for (unsigned trial = 0; trial < 13; ++trial) {
        CostUpdateDriver d(updating_cost_config());
        d.market();
        auto u = replacement(d.config, 1, {1001}, {2000});
        Status expected = Status::invalid;
        switch (trial) {
        case 0:
            u.source++;
            expected = Status::incompatible;
            break;
        case 1:
            u.identity.generation++;
            expected = Status::incompatible;
            break;
        case 2:
            u.expected_version = 0;
            expected = Status::conflict;
            break;
        case 3:
            u.version = 3;
            break;
        case 4:
            u.available = {1002};
            expected = Status::future;
            break;
        case 5:
            u.observed_through = {1002};
            expected = Status::future;
            break;
        case 6:
            u.valid_until = {1000};
            expected = Status::stale;
            break;
        case 7:
            u.provenance = {};
            break;
        case 8:
            u.model.fee_per_asset.value++;
            break;
        case 9:
            u.horizon.value++;
            break;
        case 10:
            u.model.buy_entry_extra = -1;
            break;
        case 11:
            u.model.readjustment = std::numeric_limits<double>::quiet_NaN();
            break;
        case 12:
            u.model.short_borrow_per_asset_second = std::numeric_limits<double>::infinity();
            break;
        }
        const auto decision = d.core().last_outcome().decision.id;
        const auto o = d.update(u, expected);
        CHECK(o.cost_version == 1 && o.decision.id == decision);
        CHECK(d.core().config().cost_runtime.version == 1 && d.core().cost_runtime().version == 1);
    }
    auto c = updating_cost_config();
    c.cost_updates = false;
    CostUpdateDriver d(c);
    CHECK(d.update(replacement(c, 1, {999}, {2000}), Status::unsupported).cost_version == 1);
}
void adoption() {
    for (bool parent : {false, true}) {
        CostUpdateDriver d(updating_cost_config(parent));
        d.market();
        d.mandate();
        d.submit(1, 4);
        const auto reserve = d.core().account().pending_buy_cash;
        auto u = replacement(d.config, 1, {1003}, {1010});
        auto o = d.update(u);
        CHECK(o.generated_cancels == 1 && o.decision.id == 0 && o.suggested_delta.value == 0);
        CHECK(o.account.pending_buy.value == 4 && o.account.pending_buy_cash == reserve);
        CHECK(o.cost_version == 2 && o.cost_provenance == u.provenance);
        CHECK(d.core().config().cost_runtime.version == 1 && d.core().cost_runtime().version == 2);
        CHECK(d.core().transmission_status(1, {1004}) != Status::ok);
        o = d.update(u, Status::duplicate);
        CHECK(o.cost_version == 2 && o.generated_cancels == 0);
        auto conflict = u;
        conflict.model.buy_entry_extra += .01;
        CHECK(d.update(conflict, Status::conflict).cost_version == 2);
        CHECK(d.update(replacement(d.config, 1, {1006}, {2000}), Status::conflict).cost_version ==
              2);
        CHECK(d.core().next_wakeup().value.value == 1011);
    }
}
void flow() {
    for (bool parent : {false, true}) {
        CostUpdateDriver d(updating_cost_config(parent));
        unsigned rows{};
        cost_update_cycle(
            d, [&](const Event&, const EventOutcome& o, const Observation&, const SessionEngine&) {
                ++rows;
                if (rows == 7)
                    CHECK(o.cost_version == 2 && o.decision.id == 0 && o.generated_cancels == 1);
                if (rows == 11)
                    CHECK(o.cost_status == Status::stale && o.cost_version == 2);
                if (rows == 12)
                    CHECK(o.cost_status == Status::ok && o.decision.id == 0 && o.cost_version == 3);
                if (rows == 13)
                    CHECK(o.decision.id != 0);
                if (rows == 21)
                    CHECK(o.cost_version == 3);
            });
        CHECK(rows == 24 && d.core().account().position.value == 6 &&
              d.core().account().fees.value == 60);
        CHECK(d.core().account().cash.value == 99400 * money_scale - 60 &&
              d.core().account().financing.value == 0);
        if (parent)
            CHECK(d.core().parent().phase == ParentPhase::completed &&
                  d.core().parent().escrow.value == 0);
    }
}
void capacity() {
    CostUpdateDriver d(updating_cost_config());
    for (std::uint64_t k = 1; k <= 1024; ++k) {
        auto u = replacement(d.config, k, {d.clock + 1}, {100000});
        CHECK(d.update(u).cost_version == k + 1);
    }
    CHECK(d.update(replacement(d.config, 1025, {d.clock + 1}, {100000}), Status::capacity)
              .cost_version == 1025);
    auto u = replacement(d.config, 1, {1000}, {100000});
    CHECK(d.update(u, Status::duplicate).cost_version == 1025);
    auto c = updating_cost_config();
    c.cost_runtime.version = UINT64_MAX;
    CostUpdateDriver end(c);
    u = replacement(c, UINT64_MAX, {999}, {10000});
    CHECK(end.update(u, Status::overflow).cost_version == UINT64_MAX);
}
void publication() {
    auto c = updating_cost_config();
    c.published_forecast = {true, false, 81, 1, 128, {}, {0}, c.order_latency, {1}};
    c.published_forecast.model_sha256[0] = 1;
    CostUpdateDriver d(c);
    CHECK(d.market().decision.id == 0);
    const auto publish = [&](Status expected = Status::ok) {
        Event e{};
        e.kind = EventKind::forecast;
        e.forecast = {81,
                      d.quotes == 1 ? 1U : d.seq,
                      1,
                      200,
                      c.published_forecast.model_sha256,
                      d.quote.stamp,
                      {d.clock + 1},
                      {1500},
                      c.order_latency,
                      c.forecast.horizon,
                      .12,
                      .03,
                      -.1,
                      0,
                      .2,
                      ForecastOrigin::learned,
                      Status::ok,
                      false};
        return d.emit(e, expected);
    };
    CHECK(publish().decision.id != 0);
    CHECK(d.update(replacement(c, 1, {1002}, {2000})).decision.id == 0);
    CHECK(publish(Status::stale).decision.id == 0);
    CHECK(d.market().decision.id == 0);
    const auto o = publish();
    CHECK(o.decision.id != 0 && o.cost_version == 2);
    CHECK(o.target_policy.valid_until.value == 1500);
    CostUpdateDriver first(c);
    first.market();
    first.update(replacement(c, 1, {1001}, {2000}));
    Event e{};
    e.kind = EventKind::forecast;
    e.forecast = {81,
                  1,
                  1,
                  200,
                  c.published_forecast.model_sha256,
                  first.quote.stamp,
                  {1002},
                  {1500},
                  c.order_latency,
                  c.forecast.horizon,
                  .12,
                  .03,
                  -.1,
                  0,
                  .2,
                  ForecastOrigin::learned,
                  Status::ok,
                  false};
    CHECK(first.emit(e, Status::stale).decision.id == 0);
}
void causality() {
    CostUpdateDriver d(updating_cost_config());
    d.market();
    auto u = replacement(d.config, 1, {1001}, {1001});
    CHECK(d.update(u).cost_version == 2);
    CHECK(d.core().next_wakeup().value.value == 1002);
    auto v = replacement(d.config, 2, {1002}, {2000});
    CHECK(d.update(v).cost_version == 3);
    v = replacement(d.config, 3, {1003}, {2000});
    v.observed_through = {999};
    CHECK(d.update(v, Status::invalid).cost_version == 3);
    v = replacement(d.config, 3, {1000}, {2000});
    CHECK(d.update(v, Status::invalid).cost_version == 3);
    CostUpdateDriver p(updating_cost_config(true));
    p.market();
    p.mandate();
    auto huge = replacement(p.config, 1, {1002}, {2000});
    huge.model.readjustment = 1e308;
    CHECK(p.update(huge).decision.id == 0);
    const auto o = p.market();
    CHECK(o.parent_cost.status == Status::overflow && !o.permission.may_increase &&
          o.suggested_delta.value == 0);
    auto c = updating_cost_config();
    c.epoch_source = 11;
    CostUpdateDriver epoch(c);
    Event e{};
    e.kind = EventKind::epoch_begin;
    e.epoch = {1, 11, c.identity, c.identity, {1, 2, 1}, 0};
    epoch.emit(e);
    auto update = replacement(c, 1, {1001}, {2000});
    update.identity = {1, 2, 1};
    CHECK(epoch.update(update, Status::incompatible).cost_version == 1);
}
void recovery(const std::filesystem::path& root, const char* executable) {
    auto dir = root / ("cost-updates-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    for (bool parent : {false, true}) {
        auto path = dir / (parent ? "parent" : "directional");
        std::uint64_t digest{};
        {
            CostUpdateDriver d(updating_cost_config(parent), path);
            cost_update_cycle(d, [](auto&&...) {});
            digest = d.core().digest();
        }
        const auto pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            execl(executable, executable, "read", path.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        int status{};
        CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        auto j = DurableSession::open(path);
        CHECK(j->engine().digest() == digest);
        CHECK(j->engine().config().cost_runtime.version == 1 &&
              j->engine().cost_runtime().version == 3);
        Event e{};
        e.sequence = 25;
        e.available = {1102};
        e.kind = EventKind::cost_update;
        e.cost_update = replacement(j->engine().config(), 3, {1102}, {2000});
        CHECK(j->append(e).outcome.cost_version == 4);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            throw std::runtime_error("group path");
        const std::string group = argv[1];
        if (group == "codec")
            codec();
        else if (group == "rejection")
            rejection();
        else if (group == "adoption")
            adoption();
        else if (group == "flow")
            flow();
        else if (group == "capacity")
            capacity();
        else if (group == "publication")
            publication();
        else if (group == "causality")
            causality();
        else if (group == "recovery")
            recovery(argv[2], argv[0]);
        else if (group == "read") {
            auto j = DurableSession::open(argv[2]);
            CHECK(j->engine().cost_runtime().version == 3 &&
                  j->engine().account().position.value == 6);
        } else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
