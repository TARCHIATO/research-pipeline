#include "research/build.hpp"
#include "research/risk_execution.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
std::atomic<std::uint64_t> allocations{0};
std::atomic<bool> counting{false};
void count() noexcept {
    if (counting.load(std::memory_order_relaxed))
        allocations.fetch_add(1, std::memory_order_relaxed);
}
void* allocate(std::size_t n) {
    count();
    if (void* p = std::malloc(n == 0 ? 1 : n))
        return p;
    throw std::bad_alloc();
}
void* aligned_allocate(std::size_t n, std::size_t alignment) {
    count();
    void* out = nullptr;
    if (posix_memalign(&out, alignment, n == 0 ? 1 : n) != 0)
        throw std::bad_alloc();
    return out;
}
} // namespace
void* operator new(std::size_t n) {
    return allocate(n);
}
void* operator new[](std::size_t n) {
    return allocate(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
void* operator new(std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void operator delete(void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
namespace {
using namespace research;
namespace rx = research::risk_execution;
struct Fixture {
    rx::Config c{};
    Account a{};
    Observation o{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                  {99999990},
                  {100000010},
                  {1000},
                  {1000}};
    Forecast f{o.stamp, {1000}, {1001000}, {1000000}, .003, .000002, .0003, 1};
    risk_budget::Inputs x{o.stamp,   {1000},    {1001000}, {1000000},
                          {5000000}, {1000000}, {5000000}, {110},
                          {1000},    28,        1,         risk_budget::Origin::causal_estimate};
    Permission p{OperationalState::normal, Status::ok, true, true};
    Fixture() {
        a.cash = {2000 * money_scale};
        c.budget.risk_horizon = x.risk_horizon;
        c.budget.liquidation_horizon = x.liquidation_horizon;
        c.budget.input_ttl = {1000000};
        c.budget.max_position = c.budget.max_short = {8};
        c.budget.max_child = {4};
        c.budget.max_notional = {900 * money_scale};
        c.budget.risk_money = {2000000};
        c.budget.stress_loss = {100000000};
        c.policy.target = {0, 200, {8}};
        c.policy.risk = {{8}, {900 * money_scale}, .1};
        c.policy.tracking.max_child = {4};
        c.policy.costs.fee_per_asset = {100};
    }
    void at(std::uint64_t time) {
        o.stamp.sequence++;
        o.stamp.available = o.stamp.exchange = {time};
        f.basis = o.stamp;
        f.available = {time};
        f.valid_until = {time + 1000000};
        x.basis = o.stamp;
        x.available = {time};
        x.valid_until = {time + 1000000};
    }
    void scale(std::int64_t m) {
        a.cash.value *= m;
        o.bid.value *= m;
        o.ask.value *= m;
        c.budget.max_notional.value *= m;
        c.budget.risk_money.value *= m;
        c.budget.stress_loss.value *= m;
        c.policy.risk.max_notional.value *= m;
        x.sigma_h.value *= m;
        x.stress_move.value *= m;
        x.liquidation_cost.value *= m;
        c.policy.costs.fee_per_asset.value *= m;
        f.mean_change *= m;
        f.ambiguity *= m;
        f.variance *= static_cast<double>(m) * static_cast<double>(m);
        c.policy.target.risk_aversion /= static_cast<double>(m);
    }
};
void lifecycle(const std::filesystem::path& dir) {
    Fixture t;
    auto s = std::make_unique<rx::Session>(t.c, t.a.cash);
    std::ofstream csv(dir / "session.csv");
    csv.exceptions(std::ios::badbit | std::ios::failbit);
    csv.imbue(std::locale::classic());
    csv << "index,action,time,status,order,order_state,cash,position,fees,pending_buy,pending_sell,"
           "quota,plan_status,target,suggested,cancel_buy,cancel_sell,fault\n";
    unsigned index{};
    const auto row = [&](const char* action, std::uint64_t time, Status status, std::uint64_t id) {
        const auto* o = s->order(id);
        const auto& a = s->account();
        const auto& p = s->plan();
        csv << index++ << ',' << action << ',' << time << ',' << static_cast<unsigned>(status)
            << ',' << id << ',' << (o ? static_cast<unsigned>(o->state) : 255) << ','
            << a.cash.value << ',' << a.position.value << ',' << a.fees.value << ','
            << a.pending_buy.value << ',' << a.pending_sell.value << ','
            << s->capacity_used({time}).value << ',' << static_cast<unsigned>(p.status) << ','
            << p.target.value << ',' << p.suggested.value << ',' << p.cancel_buys << ','
            << p.cancel_sells << ',' << static_cast<unsigned>(s->fault()) << '\n';
    };
    row("update", 1000, s->update(t.o, t.f, t.x, t.p, {1000}), 0);
    auto buy = s->reserve({2}, {1000});
    if (!buy)
        throw std::runtime_error("scenario buy");
    row("reserve_buy", 1000, buy.status, buy.value.id);
    row("transmit", 1000, s->transmit(buy.value.id, {1000}), buy.value.id);
    row("cancel", 1001, s->request_cancel(buy.value.id, {1001}), buy.value.id);
    row("cancel_ack", 1002, s->cancel_ack(buy.value.id, {1001}, {1002}), buy.value.id);
    row("fill", 1003,
        s->fill({1, buy.value.id, t.c.budget.identity, {1}, t.o.ask, {100}, {1000}, {1003}}),
        buy.value.id);
    row("close", 1004, s->close({1, 29, buy.value.id, t.c.budget.identity, {1}, {1001}, {1004}}),
        buy.value.id);
    row("late_fill", 1005,
        s->fill({2, buy.value.id, t.c.budget.identity, {1}, t.o.ask, {100}, {1001}, {1005}}),
        buy.value.id);
    row("timer", 1001001, s->tick({1001001}), buy.value.id);
    t.at(6001006);
    t.f.mean_change = -.003;
    row("update", 6001006, s->update(t.o, t.f, t.x, t.p, {6001006}), 0);
    auto sell = s->reserve({-4}, {6001006});
    if (!sell)
        throw std::runtime_error("scenario sell");
    row("reserve_sell", 6001006, sell.status, sell.value.id);
    t.x.market_volume = {0};
    row("volume_zero", 6001007, s->update(t.o, t.f, t.x, t.p, {6001007}), sell.value.id);
    row("fill", 6001008,
        s->fill({3, sell.value.id, t.c.budget.identity, {1}, t.o.bid, {100}, {6001006}, {6001008}}),
        sell.value.id);
    row("cancel_ack", 6001009, s->cancel_ack(sell.value.id, {6001007}, {6001009}), sell.value.id);
    row("close", 6001010,
        s->close({2, 29, sell.value.id, t.c.budget.identity, {1}, {6001007}, {6001010}}),
        sell.value.id);
    row("late_fill", 6001011,
        s->fill({4, sell.value.id, t.c.budget.identity, {1}, t.o.bid, {100}, {6001007}, {6001011}}),
        sell.value.id);
    row("timer", 12001012, s->tick({12001012}), sell.value.id);
    row("late_after_quota", 12001013,
        s->fill(
            {5, sell.value.id, t.c.budget.identity, {1}, t.o.bid, {100}, {6001007}, {12001013}}),
        sell.value.id);
}
void oracle(const std::filesystem::path& dir) {
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("new output required");
    std::ofstream out(dir / "grid.csv"), meta(dir / "metadata.json");
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "run,scale,current,buy,sell,short_limit,risk_units,step,signal,volume,used,status,"
           "reason,capital,risk_low,risk_high,child,breached,low,high,target,suggested,fallback,"
           "objective,admit1,admit2,admit3,admit4\n";
    std::uint64_t run{};
    for (auto scale : {1LL, 10LL, 1000LL})
        for (int q = -8; q <= 8; ++q)
            for (int shortcap : {0, 2, 8})
                for (int budget : {0, 1, 2, 4, 8})
                    for (int step : {1, 2})
                        for (int signal : {-1, 0, 1})
                            for (unsigned pending = 0; pending < 3; ++pending)
                                for (int volume : {0, 20, 1000}) {
                                    Fixture t;
                                    t.scale(scale);
                                    t.a.position = {q};
                                    t.c.budget.max_short = {shortcap};
                                    t.c.budget.risk_money = {budget * 1000000 * scale};
                                    t.c.policy.step = {step};
                                    t.f.mean_change = signal * .003 * static_cast<double>(scale);
                                    t.x.market_volume = {volume};
                                    auto b =
                                        reserve_proposal(t.a, Side::buy, {pending == 1 ? 1 : 0},
                                                         t.o.ask, t.c.policy.costs.fee_per_asset);
                                    auto a = b ? reserve_proposal(b.value, Side::sell,
                                                                  {pending == 2 ? 1 : 0}, t.o.bid,
                                                                  t.c.policy.costs.fee_per_asset)
                                               : Result<Account>{};
                                    if (!a)
                                        throw std::runtime_error("grid reserve");
                                    t.a = a.value;
                                    const Quantity used{pending == 0 ? 0 : 2};
                                    auto p = rx::choose(t.c, t.a, t.f, t.o, t.x, {1000}, t.p, used);
                                    out << ++run << ',' << scale << ',' << q << ','
                                        << t.a.pending_buy.value << ',' << t.a.pending_sell.value
                                        << ',' << shortcap << ',' << budget << ',' << step << ','
                                        << signal << ',' << volume << ',' << used.value << ','
                                        << static_cast<unsigned>(p.status) << ','
                                        << static_cast<unsigned>(p.reason) << ','
                                        << p.view.risk.capital_basis.value << ','
                                        << p.view.lower.value << ',' << p.view.upper.value << ','
                                        << p.view.child.value << ',' << p.view.breached << ','
                                        << p.lower.value << ',' << p.upper.value << ','
                                        << p.target.value << ',' << p.suggested.value << ','
                                        << p.fallback << ',' << p.objective;
                                    const auto side = p.target.value >= q ? Side::buy : Side::sell;
                                    for (int n = 1; n <= 4; ++n)
                                        out << ','
                                            << static_cast<unsigned>(rx::admit(t.c, t.a, t.o, t.x,
                                                                               {1000}, t.p, side,
                                                                               {n}, used)
                                                                         .status);
                                    out << '\n';
                                }
    lifecycle(dir);
    meta << "{\"source_hash\":\"" << source_hash << "\",\"build_hash\":\"" << build_contract_hash
         << "\",\"grid_rows\":" << run
         << ",\"session_rows\":18,\"session_engine_integration\":false,\"durable_recovery\":false,"
            "\"market_qualification\":false}\n";
}
int benchmark() {
    Fixture t;
    auto session = std::make_unique<rx::Session>(t.c, t.a.cash);
    std::vector<double> updates, transactions;
    updates.reserve(4096);
    transactions.reserve(64);
    using Clock = std::chrono::steady_clock;
    std::int64_t checksum{};
    counting.store(true);
    for (unsigned n = 0; n < 4096; ++n) {
        t.at(1000 + 1000ULL * n);
        const auto begin = Clock::now();
        auto s = session->update(t.o, t.f, t.x, t.p, t.o.stamp.available);
        const auto end = Clock::now();
        if (s != Status::ok)
            std::abort();
        updates.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
        checksum += session->plan().suggested.value;
    }
    for (unsigned n = 0; n < 64; ++n) {
        t.at(5000000 + 1000ULL * n);
        t.f.mean_change = n % 2 ? -.003 : .003;
        const auto begin = Clock::now();
        if (session->update(t.o, t.f, t.x, t.p, t.o.stamp.available) != Status::ok)
            std::abort();
        auto r = session->reserve({n % 2 ? -1 : 1}, t.o.stamp.available);
        if (!r || session->transmit(r.value.id, t.o.stamp.available) != Status::ok)
            std::abort();
        if (session->fill({n + 1,
                           r.value.id,
                           t.c.budget.identity,
                           {1},
                           n % 2 ? t.o.bid : t.o.ask,
                           {100},
                           t.o.stamp.available,
                           t.o.stamp.available}) != Status::ok)
            std::abort();
        const auto end = Clock::now();
        transactions.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
    }
    counting.store(false);
    const auto mean = [](const std::vector<double>& v) {
        double total{};
        for (auto x : v)
            total += x;
        return total / static_cast<double>(v.size());
    };
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"updates\":4096,\"transactions\":64,\"mean_update_ns\":" << mean(updates)
              << ",\"mean_transaction_ns\":" << mean(transactions)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"fills\":" << session->account().fill_count << ",\"checksum\":" << checksum
              << "}\n";
    return allocations.load() == 0 ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "";
        if (mode == "oracle" && argc == 3)
            oracle(argv[2]);
        else if (mode == "benchmark" && argc == 2)
            return benchmark();
        else
            throw std::invalid_argument("risk_execution_audit oracle NEW_DIRECTORY | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
