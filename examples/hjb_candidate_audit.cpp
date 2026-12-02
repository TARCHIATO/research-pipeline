#include "../scenarios/candidate_fixture.hpp"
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
    std::ofstream profiles(dir / "profiles.csv"), knots(dir / "knots.csv"),
        builds(dir / "builds.csv"), nodes(dir / "nodes.csv"), queries(dir / "queries.csv"),
        reference(dir / "oracle.csv");
    profiles << "model,family,count,terminal\n";
    knots << "model,index,time,eta,risk,drift\n";
    builds << "model,subdivisions,status,nodes,rhs,required\n";
    nodes << "model,subdivisions,index,time,segment,a,b,c,da,db,dc\n";
    queries << "model,subdivisions,time,inventory,mode,status,fallback,lower,a,b,c,value,gradient,"
               "rate,eta,risk,drift,frozen_value,frozen_rate\n";
    reference << "model,time,a_hi,a_lo,b_hi,b_lo,c_hi,c_lo\n";
    for (auto* stream : {&profiles, &knots, &builds, &nodes, &queries, &reference})
        *stream << std::setprecision(17);
    auto grid = std::make_unique<hc::Grid>();
    unsigned models{}, grids{}, node_count{}, query_count{}, reference_count{};
    for_each_candidate_model([&](unsigned id, const OracleCase& c) {
        profiles << id << ',' << c.family << ',' << c.count << ',' << c.terminal << '\n';
        for (std::size_t i = 0; i < c.count; ++i) {
            const auto& k = c.knots[i];
            knots << id << ',' << i << ',' << k.time << ',' << k.eta << ',' << k.risk << ','
                  << k.drift << '\n';
        }
        std::map<double, ho::Solution> cache;
        const auto ensure = [&](double t) {
            if (cache.contains(t))
                return;
            auto r = oracle_request(c);
            r.query = t;
            const auto o = ho::solve(r);
            if (o.status != Status::ok)
                throw std::runtime_error("oracle");
            cache.emplace(t, o);
        };
        for (auto n : {8U, 16U, 32U, 64U, 128U}) {
            const auto b = hc::build(*grid, candidate_request(c, n));
            if (b.status != Status::ok)
                throw std::runtime_error("build");
            builds << id << ',' << n << ',' << unsigned(b.status) << ',' << b.nodes << ','
                   << b.rhs_evaluations << ',' << b.required_rhs << '\n';
            ++grids;
            unsigned i{};
            for (const auto& node : grid->nodes()) {
                nodes << id << ',' << n << ',' << i++ << ',' << node.time << ',' << node.segment
                      << ',' << node.a << ',' << node.b << ',' << node.c << ',' << node.da << ','
                      << node.db << ',' << node.dc << '\n';
                ensure(node.time);
                ++node_count;
            }
            candidate_queries(c, [&](double t) {
                ensure(t);
                for (double q : {-2.0, 0.0, 2.0})
                    for (auto mode : {hc::Interpolation::linear, hc::Interpolation::hermite}) {
                        const auto v = hc::evaluate(*grid, t, q, mode);
                        if (v.status != Status::ok)
                            throw std::runtime_error("query");
                        const auto frozen = informed_hjb::evaluate(
                            {v.eta, v.risk, c.terminal, v.drift}, c.knots[c.count - 1].time - t, q);
                        if (frozen.status != Status::ok)
                            throw std::runtime_error("frozen");
                        queries << id << ',' << n << ',' << t << ',' << q << ',' << unsigned(mode)
                                << ',' << unsigned(v.status) << ',' << v.linear_fallbacks << ','
                                << v.lower << ',' << v.a << ',' << v.b << ',' << v.c << ','
                                << v.value << ',' << v.gradient << ',' << v.unconstrained_sell_rate
                                << ',' << v.eta << ',' << v.risk << ',' << v.drift << ','
                                << frozen.value << ',' << frozen.unconstrained_sell_rate << '\n';
                        ++query_count;
                    }
            });
        }
        for (const auto& [t, o] : cache) {
            reference << id << ',' << t;
            for (auto x : {o.a, o.b, o.c})
                reference << ',' << x.high << ',' << x.low;
            reference << '\n';
            ++reference_count;
        }
        models = id;
    });
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"models\":" << models
         << ",\"grids\":" << grids << ",\"nodes\":" << node_count << ",\"queries\":" << query_count
         << ",\"oracle_queries\":" << reference_count
         << ",\"scope\":\"RK4 grid and component fallback Hermite candidate; "
            "integration/interpolation/rounding/frozen model errors; not production execution\"}\n";
}
void benchmark() {
    auto grid = std::make_unique<hc::Grid>();
    const auto c = variable_oracle(4);
    const auto r = candidate_request(c, 64);
    constexpr unsigned builds = 1024, queries = 65536;
    std::uint64_t rhs{};
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < builds; ++i) {
        const auto b = hc::build(*grid, r);
        if (b.status != Status::ok)
            throw std::runtime_error("benchmark build");
        rhs += b.rhs_evaluations;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < queries; ++i) {
        const auto v = hc::evaluate(*grid, .013 + static_cast<double>(i % 64) / 32, 2);
        if (v.status != Status::ok)
            throw std::runtime_error("benchmark query");
        checksum += v.value + v.unconstrained_sell_rate;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"builds\":" << builds << ",\"queries\":" << queries
              << ",\"rhs_evaluations\":" << rhs << ",\"mean_build_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / builds
              << ",\"mean_query_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / queries
              << ",\"grid_bytes\":" << sizeof(hc::Grid)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"fixed workspace RK4 build and amortized Hermite queries; excludes "
                 "oracle, market, WAL and transport\"}\n";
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
