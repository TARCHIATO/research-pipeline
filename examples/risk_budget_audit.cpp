#include "research/build.hpp"
#include "research/risk_budget.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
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
namespace rb = research::risk_budget;
struct Scenario {
    rb::Budget b{};
    Account a{};
    Observation o{};
    rb::Inputs x{};
    Money fee{};
};
Scenario scenario(unsigned kind, std::int64_t scale) {
    Scenario s{};
    s.b.id = 1 + kind;
    s.b.risk_horizon = {1000000};
    s.b.liquidation_horizon = {5000000};
    s.b.input_ttl = {1000000};
    s.b.risk_money = {50 * money_scale * scale};
    s.b.stress_loss = {100 * money_scale * scale};
    s.b.max_notional = {900 * money_scale * scale};
    s.b.max_position = s.b.max_short = {8};
    s.b.max_child = {4};
    s.a.cash = {2000 * money_scale * scale};
    s.fee = {100 * scale};
    s.o = {{{1, 1, 1}, 10, {1000}, {1000}, Quality::valid, true},
           {(100000000 - 10) * scale},
           {(100000000 + 10) * scale},
           {1000},
           {1000}};
    s.x = {s.o.stamp,
           {1000},
           {1001000},
           s.b.risk_horizon,
           s.b.liquidation_horizon,
           {money_scale * scale},
           {5 * money_scale * scale},
           {110 * scale},
           {250},
           27,
           1,
           rb::Origin::declared_scenario};
    if (kind == 1)
        s.x.sigma_h = {50 * money_scale * scale};
    if (kind == 2)
        s.x.stress_move = {50 * money_scale * scale};
    if (kind == 3)
        s.x.market_volume = {20};
    if (kind == 4)
        s.b.leverage_ppm = s.b.concentration_ppm = 250000;
    if (kind == 5)
        s.b.concentration_ppm = 125000;
    if (kind == 6)
        s.b.max_short = {0};
    return s;
}
void oracle(const std::filesystem::path& dir) {
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("new output required");
    std::ofstream profiles(dir / "profiles.bin", std::ios::binary), csv(dir / "trace.csv"),
        meta(dir / "metadata.json");
    for (auto* f : {&profiles, &csv, &meta}) {
        f->exceptions(std::ios::badbit | std::ios::failbit);
        f->imbue(std::locale::classic());
    }
    csv << "profile,case,scale,q,buy,sell,cash,bid,ask,fee,sigma,stress_move,"
           "exit_cost,volume,status,capital,lower,upper,committed_lower,"
           "committed_upper,worst,capacity,child,risk_used,stress_used,notional_"
           "used,long_active,short_active,breached,cash_gap,initial_gap,"
           "maintenance_gap,short_gap,minimum_equity,cap0,cap1,cap2,cap3,cap4,"
           "cap5,cap6\n";
    unsigned profile{};
    std::uint64_t rows{};
    for (auto scale : {1LL, 10LL, 1000LL})
        for (unsigned kind = 0; kind < 7; ++kind) {
            auto s = scenario(kind, scale);
            s.b.id = ++profile;
            auto image = rb::encode(s.b);
            if (!image)
                throw std::runtime_error("budget encode");
            profiles.write(reinterpret_cast<const char*>(image.value.data()),
                           static_cast<std::streamsize>(image.value.size()));
            for (int q = -10; q <= 10; ++q)
                for (int buy = 0; buy < 4; ++buy)
                    for (int sell = 0; sell < 4; ++sell) {
                        auto a = s.a;
                        a.position = {q};
                        auto b = reserve_proposal(a, Side::buy, {buy}, s.o.ask, s.fee);
                        auto c = b ? reserve_proposal(b.value, Side::sell, {sell}, s.o.bid, s.fee)
                                   : Result<Account>{};
                        if (!c)
                            throw std::runtime_error("reservation");
                        const auto d = rb::assess(s.b, c.value, s.o, s.x, {1000});
                        if (d.status != Status::ok)
                            throw std::runtime_error("assessment");
                        csv << profile << ',' << kind << ',' << scale << ',' << q << ',' << buy
                            << ',' << sell << ',' << a.cash.value << ',' << s.o.bid.value << ','
                            << s.o.ask.value << ',' << s.fee.value << ',' << s.x.sigma_h.value
                            << ',' << s.x.stress_move.value << ',' << s.x.liquidation_cost.value
                            << ',' << s.x.market_volume.value << ','
                            << static_cast<unsigned>(d.status) << ',' << d.capital_basis.value
                            << ',' << d.lower.value << ',' << d.upper.value << ','
                            << d.committed_lower.value << ',' << d.committed_upper.value << ','
                            << d.worst_absolute.value << ',' << d.liquidation_capacity.value << ','
                            << d.child_limit.value << ',' << d.risk_used.value << ','
                            << d.stress_used.value << ',' << d.notional_used.value << ','
                            << d.long_active << ',' << d.short_active << ',' << d.breached << ','
                            << d.capital_state.cash_gap.value << ','
                            << d.capital_state.initial_gap.value << ','
                            << d.capital_state.maintenance_gap.value << ','
                            << d.capital_state.short_gap.value << ','
                            << d.capital_state.minimum_equity.value;
                        for (auto cap : d.caps)
                            csv << ',' << cap.value;
                        csv << '\n';
                        ++rows;
                    }
        }
    meta << "{\"source_hash\":\"" << source_hash << "\",\"build_hash\":\"" << build_contract_hash
         << "\",\"profiles\":" << profile << ",\"rows\":" << rows
         << ",\"origin\":\"declared_scenario\",\"runtime_enforcement\":false,"
            "\"market_qualification\":false}\n";
}
int benchmark() {
    using Clock = std::chrono::steady_clock;
    auto s = scenario(0, 1);
    std::vector<double> elapsed;
    elapsed.reserve(4096);
    std::int64_t checksum{};
    counting.store(true);
    for (unsigned n = 0; n < 4096; ++n) {
        s.a.position = {static_cast<std::int64_t>(n % 17) - 8};
        const auto begin = Clock::now();
        const auto d = rb::assess(s.b, s.a, s.o, s.x, {1000});
        const auto end = Clock::now();
        if (d.status != Status::ok)
            std::abort();
        checksum += d.upper.value + d.committed_lower.value + static_cast<std::int64_t>(d.breached);
        elapsed.push_back(std::chrono::duration<double, std::nano>(end - begin).count());
    }
    counting.store(false);
    double total{};
    for (auto t : elapsed)
        total += t;
    std::sort(elapsed.begin(), elapsed.end());
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":4096,\"mean_ns\":" << total / 4096
              << ",\"p50_ns\":" << elapsed[2048] << ",\"p95_ns\":" << elapsed[3891]
              << ",\"p99_ns\":" << elapsed[4055] << ",\"max_ns\":" << elapsed.back()
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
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
            throw std::invalid_argument("risk_budget_audit oracle NEW_DIRECTORY | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
