#include "research/build.hpp"
#include "research/risk_estimator.hpp"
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
namespace re = research::risk_estimator;
re::Config config(unsigned kind, std::int64_t scale) {
    re::Config c{};
    c.window = 16;
    c.minimum_returns = 4;
    c.cadence = {100000};
    c.risk_horizon = {1000000};
    c.liquidation_horizon = {5000000};
    c.ttl = {1000000};
    c.sigma_floor = {100 * scale};
    c.sigma_ceiling = {200000 * scale};
    c.stress_floor = {1000 * scale};
    c.exit_cost_floor = {110 * scale};
    c.fee_per_asset = {100 * scale};
    c.volume_ceiling = {10000};
    if (kind == 3) {
        c.volume_mode = re::VolumeMode::declared_scenario;
        c.declared_volume = {40};
    }
    if (kind == 4)
        c.volume_floor = {100};
    if (kind == 5)
        c.volume_ceiling = {25};
    if (kind == 6) {
        c.window = 4;
        c.minimum_returns = 2;
        c.risk_horizon = {700000};
        c.liquidation_horizon = {900000};
        c.volume_haircut_ppm = 333333;
    }
    return c;
}
Observation quote(unsigned kind, unsigned n, std::int64_t mid, std::int64_t scale) {
    const Time t{1000000000 + static_cast<std::uint64_t>(n) * 100000};
    return {{{1, 1, 1}, n + 1, t, t, Quality::valid, true},
            {(mid - 10) * scale},
            {(mid + 10 + (kind == 1 ? 0 : n % 3)) * scale},
            {1000},
            {1000}};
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
    csv << "profile,case,scale,index,time,bid,ask,interval_volume,volume_complete,status,reason,"
           "returns,begin,end,squared_hi,squared_lo,volume_hi,volume_lo,raw_sigma,raw_volume,"
           "haircutted_volume,flags,sigma,stress,exit_cost,forecast_volume,origin,source,version,"
           "valid_until,assessment_status,lower,upper,breached\n";
    unsigned profile{};
    std::uint64_t rows{};
    for (auto scale : {1LL, 10LL, 1000LL})
        for (unsigned kind = 0; kind < 7; ++kind) {
            ++profile;
            auto c = config(kind, scale);
            c.version = profile;
            auto image = re::encode(c);
            if (!image)
                throw std::runtime_error("config");
            profiles.write(reinterpret_cast<const char*>(image.value.data()),
                           static_cast<std::streamsize>(image.value.size()));
            re::Estimator estimator(c);
            std::int64_t mid = 100000000;
            risk_budget::Budget budget{};
            budget.risk_horizon = c.risk_horizon;
            budget.liquidation_horizon = c.liquidation_horizon;
            budget.input_ttl = c.ttl;
            budget.max_position = budget.max_short = {8};
            budget.max_child = {4};
            budget.max_notional = {900 * money_scale * scale};
            budget.risk_money = {5000 * scale};
            budget.stress_loss = {20000 * scale};
            for (unsigned n = 0; n <= 128; ++n) {
                std::int64_t delta =
                    kind == 1 ? 0
                              : (n % 2 ? 1 : -1) * (100 + static_cast<std::int64_t>(n % 5) * 40);
                if (kind == 2 && n == 40)
                    delta = 3000000;
                if (kind == 2 && n == 41)
                    delta = -3000000;
                if (n)
                    mid += delta;
                const auto o = quote(kind, n, mid, scale);
                std::int64_t volume = kind == 1 || kind == 3 ? 0
                                      : kind == 4            ? 1
                                      : kind == 5            ? 10000000
                                                  : 100 + static_cast<std::int64_t>(n % 11) * 7;
                const bool complete = kind != 3;
                const auto status =
                    n ? estimator.push(
                            {o, {o.stamp.available.value - c.cadence.value}, {volume}, complete},
                            o.stamp.available)
                      : estimator.restart(o, o.stamp.available);
                if (status != Status::ok)
                    throw std::runtime_error("stream");
                auto e = estimator.read(o.stamp.available);
                risk_budget::Assessment a{};
                if (e.status == Status::ok) {
                    Account account{};
                    account.cash = {1000 * money_scale * scale};
                    account.position = {static_cast<std::int64_t>(n % 17) - 8};
                    auto buy =
                        reserve_proposal(account, Side::buy, {static_cast<std::int64_t>(n % 3)},
                                         o.ask, c.fee_per_asset);
                    auto sell = buy ? reserve_proposal(buy.value, Side::sell, {n % 5 == 0 ? 1 : 0},
                                                       o.bid, c.fee_per_asset)
                                    : Result<Account>{};
                    if (!sell)
                        throw std::runtime_error("reserve");
                    a = risk_budget::assess(budget, sell.value, o, e.inputs, o.stamp.available);
                    if (a.status != Status::ok)
                        throw std::runtime_error("bridge");
                }
                csv << profile << ',' << kind << ',' << scale << ',' << n << ','
                    << o.stamp.available.value << ',' << o.bid.value << ',' << o.ask.value << ','
                    << (n ? volume : 0) << ',' << (n ? complete : false) << ','
                    << static_cast<unsigned>(e.status) << ',' << static_cast<unsigned>(e.reason)
                    << ',' << e.returns << ',' << e.begin.value << ',' << e.end.value << ','
                    << e.squared_hi << ',' << e.squared_lo << ',' << e.volume_hi << ','
                    << e.volume_lo << ',' << e.raw_sigma.value << ',' << e.raw_volume.value << ','
                    << e.haircutted_volume.value << ',' << e.flags << ',' << e.inputs.sigma_h.value
                    << ',' << e.inputs.stress_move.value << ',' << e.inputs.liquidation_cost.value
                    << ',' << e.inputs.market_volume.value << ','
                    << static_cast<unsigned>(e.inputs.origin) << ',' << e.inputs.source << ','
                    << e.inputs.version << ',' << e.inputs.valid_until.value << ','
                    << static_cast<unsigned>(a.status) << ',' << a.lower.value << ','
                    << a.upper.value << ',' << a.breached << '\n';
                ++rows;
            }
        }
    meta << "{\"source_hash\":\"" << source_hash << "\",\"build_hash\":\"" << build_contract_hash
         << "\",\"profiles\":21,\"rows\":" << rows
         << ",\"runtime_enforcement\":false,\"market_qualification\":false}\n";
}
int benchmark() {
    using Clock = std::chrono::steady_clock;
    auto c = config(0, 1);
    re::Estimator estimator(c);
    if (estimator.restart(quote(0, 0, 100000000, 1), {1000000000}) != Status::ok)
        std::abort();
    std::vector<double> elapsed;
    elapsed.reserve(4096);
    std::int64_t checksum{};
    counting.store(true);
    for (unsigned n = 1; n <= 4096; ++n) {
        auto o = quote(0, n, 100000000 + static_cast<std::int64_t>(n % 7) * 100, 1);
        const auto start = Clock::now();
        auto status = estimator.push({o, {o.stamp.available.value - c.cadence.value}, {100}, true},
                                     o.stamp.available);
        auto r = estimator.read(o.stamp.available);
        const auto end = Clock::now();
        if (status != Status::ok || (n >= 4 && r.status != Status::ok))
            std::abort();
        checksum += r.inputs.sigma_h.value + r.inputs.market_volume.value;
        elapsed.push_back(std::chrono::duration<double, std::nano>(end - start).count());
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
            throw std::invalid_argument("risk_estimator_audit oracle NEW_DIRECTORY | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
