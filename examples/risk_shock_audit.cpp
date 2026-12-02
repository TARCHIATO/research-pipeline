#include "../scenarios/shock_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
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
namespace rs = research::risk_shock;
void oracle(const std::filesystem::path& path) {
    if (!std::filesystem::create_directory(path))
        throw std::runtime_error("new output directory required");
    std::ofstream profiles(path / "profiles.csv"), policies(path / "policies.csv"),
        liquidations(path / "liquidations.csv");
    profiles.exceptions(std::ios::badbit | std::ios::failbit);
    policies.exceptions(std::ios::badbit | std::ios::failbit);
    liquidations.exceptions(std::ios::badbit | std::ios::failbit);
    profiles << "case,reference,sign,sigma,gap,half_spread,announced_volume,execution_volume,"
                "latency,status,initial_risk,before_mark,shock_mark,gap_loss,lower,upper,risk_used,"
                "stress_used,breached,same_guarded_target,cash,position,fees\n";
    policies << "case,policy,status,reason,requested,guarded_target,suggested,requested_risk,"
                "guarded_risk,clipped\n";
    liquidations << "case,volume_model,status,reason,duration,capacity,remaining,children,cash,"
                    "fees,exit_cost,cost_defined\n";
    auto work = std::make_unique<liquidation_schedule::Workspace>();
    std::uint64_t collapsed{}, blocked{}, delayed{};
    for_each_shock([&](const ShockCase& c) {
        auto f = std::make_unique<ScheduleFixture>(c.reference * c.sign, 100);
        const auto cal = prepare_shock(*f, c);
        const auto r = rs::compare(cal, f->input, f->ledger, {c.execution_volume}, *work);
        if (r.status != Status::ok)
            throw std::runtime_error("comparison failed");
        const auto& a = f->ledger.account();
        profiles << c.id << ',' << c.reference << ',' << c.sign << ',' << c.sigma << ',' << c.gap
                 << ',' << c.half_spread << ',' << c.announced_volume << ',' << c.execution_volume
                 << ',' << c.latency << ',' << static_cast<unsigned>(r.status) << ','
                 << r.initial_risk.value << ',' << r.before_mark.value << ',' << r.shock_mark.value
                 << ',' << r.gap_loss.value << ',' << r.assessment.lower.value << ','
                 << r.assessment.upper.value << ',' << r.assessment.risk_used.value << ','
                 << r.assessment.stress_used.value << ',' << r.assessment.breached << ','
                 << r.same_guarded_target << ',' << a.cash.value << ',' << a.position.value << ','
                 << a.fees.value << '\n';
        for (const auto& p : r.candidates)
            policies << c.id << ',' << static_cast<unsigned>(p.policy) << ','
                     << static_cast<unsigned>(p.status) << ',' << static_cast<unsigned>(p.reason)
                     << ',' << p.requested.value << ',' << p.guarded_target.value << ','
                     << p.suggested.value << ',' << p.requested_risk.value << ','
                     << p.guarded_risk.value << ',' << p.clipped << '\n';
        for (unsigned i = 0; i < 2; ++i) {
            const auto& l = i ? r.execution_scenario : r.announced;
            liquidations << c.id << ',' << i << ',' << static_cast<unsigned>(l.status) << ','
                         << static_cast<unsigned>(l.reason) << ',' << l.duration.value << ','
                         << l.capacity.value << ',' << l.remaining.value << ',' << l.children << ','
                         << l.final_cash.value << ',' << l.final_fees.value << ','
                         << l.exit_cost.value << ',' << l.cost_defined << '\n';
        }
        collapsed += r.same_guarded_target;
        blocked += !r.execution_scenario.cost_defined;
        delayed += r.execution_scenario.cost_defined &&
                   r.execution_scenario.duration.value > r.announced.duration.value;
    });
    std::ofstream meta(path / "metadata.json");
    meta.exceptions(std::ios::badbit | std::ios::failbit);
    meta << "{\"source_hash\":\"" << source_hash << "\",\"profiles\":" << shock_case_count
         << ",\"policies_per_profile\":3,\"liquidation_models_per_profile\":2,\"same_guarded_"
            "targets\":"
         << collapsed << ",\"blocked_execution_scenarios\":" << blocked
         << ",\"delayed_execution_scenarios\":" << delayed
         << ",\"initial_inventory_matched\":true,\"execution_volume_used_for_sizing\":false,"
            "\"targets_executed\":false,\"public_synthetic_sensitivity\":true,\"heldout_opened\":"
            "false,\"market_qualification\":false}\n";
}
void benchmark() {
    auto f = std::make_unique<ScheduleFixture>(2, 100);
    ShockCase c{};
    c.execution_volume = 10;
    const auto cal = prepare_shock(*f, c);
    auto work = std::make_unique<liquidation_schedule::Workspace>();
    (void)rs::compare(cal, f->input, f->ledger, {c.execution_volume}, *work);
    allocations = 0;
    counting = true;
    constexpr unsigned repeats = 256;
    std::uint64_t checksum{};
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < repeats; ++i) {
        const auto r = rs::compare(cal, f->input, f->ledger, {c.execution_volume}, *work);
        if (r.status != Status::ok)
            std::abort();
        checksum += r.announced.duration.value + r.execution_scenario.duration.value;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    const auto elapsed = std::chrono::duration<double, std::nano>(end - begin).count();
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"comparisons\":" << repeats
              << ",\"projections_per_comparison\":2,\"mean_comparison_ns\":" << elapsed / repeats
              << ",\"workspace_bytes\":" << sizeof(*work)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "oracle")
            oracle(argv[2]);
        else if (argc == 2 && std::string_view(argv[1]) == "benchmark")
            benchmark();
        else
            throw std::runtime_error("usage: risk_shock_audit oracle NEW_DIRECTORY | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
