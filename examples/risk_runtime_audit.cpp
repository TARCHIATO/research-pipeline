#include "../scenarios/risk_runtime_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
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
                 "order2_state,order2_filled,digest,wire\n";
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
    std::cout << ',' << o.digest << ',';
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
void cycle(const std::filesystem::path& path) {
    RiskDriver d(risk_config(), path);
    const auto record = [&](const EventOutcome& o) { row(d.last, o, d.core()); };
    record(d.market(Status::unavailable));
    record(d.update());
    record(d.submit(1, 2));
    const auto sent = d.time;
    record(d.fact(EventKind::transmitted, 1));
    record(d.fact(EventKind::accepted, 1, {d.time + 1}));
    Event e{};
    e.kind = EventKind::fill;
    e.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {sent}, {d.time + 1}};
    record(d.emit(e));
    auto o = d.update({0});
    record(o);
    const auto cancel = o.cancel_id;
    record(d.fact(EventKind::cancel_accepted, cancel, {d.time + 1}));
    record(d.fact(EventKind::timer, 0));
    e = {};
    e.kind = EventKind::order_closure;
    e.closure = {1, 9, 1, d.config.identity, {1}, {d.time}, {d.time + 1}};
    record(d.emit(e));
    d.time += d.config.risk_control.budget.liquidation_horizon.value;
    record(d.fact(EventKind::timer, 0)); // old quota expired, model expired too
    e = {};
    e.kind = EventKind::fill;
    e.fill = {2, 1, d.config.identity, {1}, d.quote.ask, {100}, {sent}, {d.time + 1}};
    record(d.emit(e)); // real late fact reactivates original quota
    record(d.market(Status::stale));
    e = {};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(d.config, d.quote, 2, {d.time + 1});
    e.risk_update.inputs.sigma_h = {2000000};
    record(d.emit(e));
    record(d.submit(2, -1));
    const auto sell_sent = d.time;
    record(d.fact(EventKind::transmitted, 2));
    e = {};
    e.kind = EventKind::fill;
    e.fill = {3, 2, d.config.identity, {1}, d.quote.bid, {100}, {sell_sent}, {d.time + 1}};
    record(d.emit(e));
    e = {};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(d.config, d.quote, 3, {d.time + 2});
    record(d.emit(e, Status::future));
    record(d.fact(EventKind::timer, 0));
    record(d.update());
    auto duplicate = d.last;
    record(d.emit(duplicate, Status::duplicate));
    e = {};
    e.kind = EventKind::cash_posting;
    e.cash = {1, 8, 0, d.config.identity, CashKind::debit_interest, {50}, {1}, {2}, {d.time + 1}};
    record(d.emit(e));
    d.time = d.core().last_outcome().risk_valid_until.value;
    record(d.fact(EventKind::timer, 0));
    record(d.market(Status::stale));
    record(d.update());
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
int benchmark() {
    RiskDriver d;
    d.market(Status::unavailable);
    d.update();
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
            throw std::runtime_error("trace NEW_JOURNAL | replay JOURNAL | benchmark");
        header();
        if (std::string_view(argv[1]) == "trace")
            cycle(argv[2]);
        else if (std::string_view(argv[1]) == "replay")
            replay(argv[2]);
        else
            throw std::runtime_error("mode");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
