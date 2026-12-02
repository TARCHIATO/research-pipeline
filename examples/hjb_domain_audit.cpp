#include "../scenarios/domain_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <new>
using namespace research;
using namespace research::qualification;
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
void oracle(const std::filesystem::path& dir) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output exists");
    std::filesystem::create_directories(dir);
    std::ofstream policies(dir / "policies.csv"), path(dir / "path.csv"),
        boundaries(dir / "boundaries.csv"), points(dir / "points.csv");
    policies
        << "id,eta,kappa,mu,q,T,mandate,status,start,duration,end,v0,acceleration,residual,peak,"
           "exposure,impact,drift_cost,terminal_cost,objective,mass_residual,completed,optimal\n";
    path << "id,t,status,q,v,cost,at_terminal\n";
    boundaries << "eta,risk,kappa,T,q,status,defined,critical,sensitivity,a\n";
    points << "id,t,T,q,eta,a,b,cap,uncertainty,status,direction,rate,zero,lower,upper,average,"
              "capacity,incidents,compatible,possible\n";
    for (auto* s : {&policies, &path, &boundaries, &points})
        *s << std::setprecision(17);
    unsigned count{}, valid{}, reads{}, boundary_count{}, point_count{};
    for_each_domain_policy([&](unsigned id, const hd::Policy& p) {
        const auto& s = p.scenario;
        count = id;
        policies << id << ',' << s.eta << ',' << s.terminal << ',' << s.drift << ',' << s.inventory
                 << ',' << s.horizon << ',' << unsigned(p.mandate) << ',' << unsigned(p.status)
                 << ',' << p.start << ',' << p.duration << ',' << p.end << ',' << p.initial_rate
                 << ',' << p.acceleration << ',' << p.remaining << ',' << p.peak_rate << ','
                 << p.exposure << ',' << p.impact << ',' << p.drift_cost << ',' << p.terminal_cost
                 << ',' << p.objective << ',' << p.mass_residual << ',' << p.completed << ','
                 << p.optimal_for_declared_problem << '\n';
        if (p.status != Status::ok)
            return;
        ++valid;
        domain_queries(p, [&](double t) {
            const auto v = hd::sample(p, t);
            if (v.status != Status::ok)
                throw std::runtime_error("path status");
            path << id << ',' << t << ',' << unsigned(v.status) << ',' << v.inventory << ','
                 << v.rate << ',' << v.running_cost << ',' << v.at_terminal << '\n';
            ++reads;
        });
    });
    for (double eta : {.25, 1., 4.})
        for (double risk : {0., .5, 4.})
            for (double k : {0., .5, 4.})
                for (double t : {0., .25, 1., 2.})
                    for (double q : {0., 1., 4.}) {
                        const auto b = hd::constant_buy_boundary({eta, risk, k, 0}, t, q);
                        boundaries << eta << ',' << risk << ',' << k << ',' << t << ',' << q << ','
                                   << unsigned(b.status) << ',' << b.defined << ','
                                   << b.critical_drift << ',' << b.rate_sensitivity << ',' << b.a
                                   << '\n';
                        ++boundary_count;
                        for (double mu : {-16., 0., 16.}) {
                            const auto c = informed_hjb::solve({eta, risk, k, mu}, t);
                            if (c.status != Status::ok)
                                throw std::runtime_error("coefficients");
                            for (double inventory : {-1., 0., q})
                                for (double cap : {0., 1., 16.})
                                    for (double e : {0., .01}) {
                                        const hd::Point p{Status::ok, 0,   t,   inventory, eta,
                                                          c.a,        c.b, cap, e};
                                        const auto a = hd::assess(p);
                                        points << ++point_count << ',' << p.time << ',' << p.horizon
                                               << ',' << p.inventory << ',' << p.eta << ',' << p.a
                                               << ',' << p.b << ',' << p.maximum_rate << ','
                                               << p.rate_uncertainty << ',' << unsigned(a.status)
                                               << ',' << unsigned(a.direction) << ',' << a.rate
                                               << ',' << a.zero_drift_rate << ',' << a.rate_lower
                                               << ',' << a.rate_upper << ',' << a.required_average
                                               << ',' << a.remaining_capacity << ',' << a.incidents
                                               << ',' << a.sell_only_compatible << ','
                                               << a.completion_possible_under_constant_capacity
                                               << '\n';
                                    }
                        }
                    }
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"policies\":" << count
         << ",\"valid\":" << valid << ",\"path_reads\":" << reads
         << ",\"boundaries\":" << boundary_count << ",\"points\":" << point_count
         << ",\"scope\":\"scalar constant r=0 sell-only references, soft/hard mandates, explicit "
            "projection comparison; no production integration or market claims\"}\n";
}
void benchmark() {
    constexpr unsigned n = 131072;
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const hd::Scenario s{1, 4, static_cast<double>(i % 65) - 32, 1, 1};
        const auto p = hd::sell_only_reference(s);
        if (p.status != Status::ok)
            throw std::runtime_error("benchmark policy");
        checksum += p.objective;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto a =
            hd::assess({Status::ok, 0, 1, 1, 1, 2, static_cast<double>(i % 65) - 32, 4, .01});
        checksum += a.rate;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"iterations\":" << n << ",\"mean_policy_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / n
              << ",\"mean_assessment_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / n
              << ",\"policy_bytes\":" << sizeof(hd::Policy)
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
            throw std::invalid_argument("oracle NEW_DIR | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
