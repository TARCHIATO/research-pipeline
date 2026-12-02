#include "../scenarios/liquidation_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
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
using namespace research::qualification;
void header() {
    std::cout << "event,kind,time,status,action,risk_status,version,expiry,decision,"
                 "published,target,lower,upper,suggested,tracked_child,breached,quota,"
                 "cash,position,fees,financing,pending_buy,pending_sell,buy_cash,sell_"
                 "cash,buy_fees,sell_fees,cancels,cancel_id,unresolved,capital,"
                 "committed_lower,committed_upper,equity,order1_state,order1_filled,"
                 "order2_state,order2_filled,digest,pace_status,pace_next_status,pace_initialized,"
                 "pace_active,pace_clock,pace_until,pace_rate,pace_available,pace_credit_lo,pace_"
                 "credit_hi,pace_next,unpaced,paced,liq_status,liq_reason,liq_work,liq_capacity,"
                 "liq_remaining,liq_steady,liq_steady_defined,liq_within,liq_pace_status,liq_pace_"
                 "defined,liq_pace_delay,liq_beyond,liq_live,liq_quota,liq_stress,wire\n";
}
void row(const Event& e, const EventOutcome& o, const SessionEngine& core) {
    const auto& a = o.account;
    const auto& p = o.risk_plan;
    std::cout << e.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
              << ',' << static_cast<unsigned>(o.status) << ','
              << static_cast<unsigned>(o.action_status) << ','
              << static_cast<unsigned>(o.risk_status) << ',' << o.risk_version << ','
              << o.risk_valid_until.value << ',' << o.decision.id << ',' << o.decision.target.value
              << ',' << p.target.value << ',' << p.lower.value << ',' << p.upper.value << ','
              << o.suggested_delta.value << ',' << p.suggested.value << ',' << p.view.breached
              << ',' << o.risk_capacity_used.value << ',' << a.cash.value << ',' << a.position.value
              << ',' << a.fees.value << ',' << a.financing.value << ',' << a.pending_buy.value
              << ',' << a.pending_sell.value << ',' << a.pending_buy_cash.value << ','
              << a.pending_sell_cash.value << ',' << a.pending_buy_fees.value << ','
              << a.pending_sell_fees.value << ',' << o.generated_cancels << ',' << o.cancel_id
              << ',' << o.unresolved_cancels << ',' << p.view.risk.capital_basis.value << ','
              << p.view.risk.committed_lower.value << ',' << p.view.risk.committed_upper.value
              << ',' << o.equity.value;
    for (std::uint64_t id : {1U, 2U}) {
        auto* order = core.order(id);
        std::cout << ',' << (order ? static_cast<unsigned>(order->state) : 0U) << ','
                  << (order ? order->filled.value : 0);
    }
    const auto& pv = o.risk_pacing;
    const auto& l = o.liquidation;
    std::cout << ',' << o.digest << ',' << static_cast<unsigned>(pv.status) << ','
              << static_cast<unsigned>(pv.next_status) << ',' << pv.initialized << ',' << pv.active
              << ',' << pv.clock.value << ',' << pv.valid_until.value << ',' << pv.rate.value << ','
              << pv.available.value << ',' << pv.credit_lo << ',' << pv.credit_hi << ','
              << pv.next_unit.value << ',' << pv.unpaced.value << ',' << pv.paced.value << ','
              << static_cast<unsigned>(l.status) << ',' << static_cast<unsigned>(l.reason) << ','
              << l.workload.value << ',' << l.capacity.value << ',' << l.quota_remaining.value
              << ',' << l.steady_duration.value << ',' << l.steady_defined << ','
              << l.steady_within_horizon << ',' << static_cast<unsigned>(l.pacing_status) << ','
              << l.pacing_defined << ',' << l.pacing_delay.value << ',' << l.beyond_validity << ','
              << l.live_commitments << ',' << l.quota_release_required << ',' << l.stress_loss.value
              << ',';

    const auto wire = encode_event(e);
    if (!wire)
        throw std::runtime_error("wire");
    constexpr char digits[] = "0123456789abcdef";
    for (auto b : wire.value.view()) {
        const auto x = std::to_integer<unsigned>(b);
        std::cout << digits[x >> 4] << digits[x & 15];
    }
    std::cout << '\n';
}
void replay(const std::filesystem::path& path) {
    auto journal = DurableSession::open(path);
    auto core = std::make_unique<SessionEngine>(journal->engine().config());
    std::uint64_t cursor{};
    for (;;) {
        const auto event = journal->read_event(cursor);
        if (event.status == Status::unavailable)
            break;
        if (!event)
            throw std::runtime_error("read");
        const auto out = core->apply(event.value);
        if (!out.consumed)
            throw std::runtime_error("consume");
        row(event.value, out, *core);
    }
    if (core->digest() != journal->engine().digest())
        throw std::runtime_error("digest");
}
void oracle(const std::filesystem::path& dir) {
    if (std::filesystem::exists(dir))
        throw std::runtime_error("new output directory");
    std::filesystem::create_directories(dir);
    std::ofstream out(dir / "grid.csv");
    out << "row,horizon,capacity,burst,spent,time,available,credit_lo,credit_hi,next_status,next_"
           "unit,workload,delay_status,delay,forecast_status,steady,steady_defined,within,quota_"
           "remaining,pacing_status,pacing_defined,pacing_delay,beyond,quota_required,reason\n";
    std::uint64_t rows{};
    for (std::uint64_t h : std::array<std::uint64_t, 4>{1, 7, 1000, UINT64_MAX})
        for (std::int64_t cap : std::array<std::int64_t, 5>{0, 1, 3, 100, max_policy_quantity})
            for (std::int64_t burst : {1, 2, 4})
                for (std::int64_t spent : {0, 1}) {
                    if (spent && cap == 0)
                        continue;
                    risk_liquidation::Pacer p({true, {burst}}, {h});
                    if (p.publish({cap}, {UINT64_MAX}, {0}) != Status::ok)
                        throw std::runtime_error("oracle publish");
                    if (spent && p.reserve({spent}, {0}) != Status::ok)
                        throw std::runtime_error("oracle debit");
                    for (std::uint64_t now :
                         std::array<std::uint64_t, 6>{0, 1, 6, 7, 1000, UINT64_MAX})
                        for (std::int64_t work :
                             std::array<std::int64_t, 5>{0, 1, 5, max_policy_quantity, INT64_MAX}) {
                            const auto v = p.view({now});
                            const auto d = p.ideal_delay({work}, {now});
                            const auto f = risk_liquidation::forecast({work}, {cap}, {spent}, {h},
                                                                      {0}, false, &p, {now});
                            out << ++rows << ',' << h << ',' << cap << ',' << burst << ',' << spent
                                << ',' << now << ',' << v.available.value << ',' << v.credit_lo
                                << ',' << v.credit_hi << ',' << static_cast<unsigned>(v.next_status)
                                << ',' << v.next_unit.value << ',' << work << ','
                                << static_cast<unsigned>(d.status) << ',' << d.value.value << ','
                                << static_cast<unsigned>(f.status) << ',' << f.steady_duration.value
                                << ',' << f.steady_defined << ',' << f.steady_within_horizon << ','
                                << f.quota_remaining.value << ','
                                << static_cast<unsigned>(f.pacing_status) << ',' << f.pacing_defined
                                << ',' << f.pacing_delay.value << ',' << f.beyond_validity << ','
                                << f.quota_release_required << ','
                                << static_cast<unsigned>(f.reason) << '\n';
                        }
                }
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"rows\":" << rows
         << ",\"market_qualification\":false}\n";
}
int benchmark() {
    auto c = paced_config();
    c.risk_control.budget.input_ttl = c.forecast.ttl = {1000000000000};
    RiskDriver d(c);
    d.market(Status::unavailable);
    d.update();
    risk_liquidation::Pacer pure({true, {1}}, {7});
    if (pure.publish({100}, {UINT64_MAX}, {0}) != Status::ok)
        std::abort();
    std::uint64_t pure_debits{};
    const auto pure_begin = std::chrono::steady_clock::now();
    counting.store(true);
    for (std::uint64_t n = 0; n < 1000000; ++n) {
        if (pure.reserve({1}, {n}) != Status::ok)
            std::abort();
        ++pure_debits;
    }
    counting.store(false);
    const auto pure_ns =
        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - pure_begin)
            .count() /
        1000000.;
    std::vector<double> timers, transactions;
    timers.reserve(4096);
    transactions.reserve(64);
    using Clock = std::chrono::steady_clock;
    counting.store(true);
    for (unsigned n = 0; n < 4096; ++n) {
        const auto begin = Clock::now();
        d.fact(EventKind::timer, 0);
        const auto end = Clock::now();
        timers.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
    }
    for (unsigned n = 0; n < 64; ++n) {
        d.time += 50000;
        const auto begin = Clock::now();
        Event e{};
        e.kind = EventKind::observation;
        auto o = d.quote;
        o.stamp.sequence = ++d.quotes;
        o.stamp.exchange = o.stamp.available = {d.time + 1};
        o.bid_size = {n % 2 ? 1000 : 3000};
        o.ask_size = {n % 2 ? 3000 : 1000};
        e.observation = d.quote = o;
        d.emit(e);
        const auto id = n + 1ULL;
        d.submit(id, n % 2 ? -1 : 1);
        const auto sent = d.time;
        d.fact(EventKind::transmitted, id);
        e = {};
        e.kind = EventKind::fill;
        e.fill = {id,    id,     d.config.identity, {1}, n % 2 ? o.bid : o.ask,
                  {100}, {sent}, {d.time + 1}};
        d.emit(e);
        const auto end = Clock::now();
        transactions.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
    }
    counting.store(false);
    const auto mean = [](const std::vector<double>& xs) {
        double total{};
        for (double x : xs)
            total += x;
        return total / static_cast<double>(xs.size());
    };
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"timers\":4096,\"transactions\":64,\"mean_timer_ns\":" << mean(timers)
              << ",\"mean_transaction_ns\":" << mean(transactions)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"pure_debits\":" << pure_debits << ",\"mean_pure_reserve_ns\":" << pure_ns
              << ",\"fills\":" << d.core().account().fill_count
              << ",\"position\":" << d.core().account().position.value << "}\n";
    return allocations.load() == 0 ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "benchmark")
            return benchmark();
        if (argc != 3)
            throw std::runtime_error(
                "trace NEW_JOURNAL | replay JOURNAL | oracle NEW_DIRECTORY | benchmark");
        const std::string_view mode = argv[1];
        if (mode == "oracle") {
            oracle(argv[2]);
            return 0;
        }
        header();
        if (mode == "trace") {
            RiskDriver d(paced_config(), argv[2]);
            liquidation_cycle(d, row);
        } else if (mode == "replay")
            replay(argv[2]);
        else
            throw std::runtime_error("mode");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
