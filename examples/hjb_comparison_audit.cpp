#include "../scenarios/comparison_fixture.hpp"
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
    std::ofstream problems(dir / "problems.csv"), grids(dir / "grids.csv"),
        builds(dir / "builds.csv"), nodes(dir / "nodes.csv"), metrics(dir / "metrics.csv"),
        paths(dir / "paths.csv");
    std::ofstream coefficients(dir / "candidate.csv");
    coefficients << std::setprecision(17) << "id,n,index,t,a,b,da,db\n";
    problems
        << "id,family,mandate,amplitude,eta,risk,kappa,Q,T,model0,model1,truth0,truth1,target\n";
    grids << "grid,n,index,exact,rk4\n";
    builds << "id,n,grid,status,rhs,exact_raw,rk4_raw,exact_scale,rk4_scale,exact_shoot,truth_"
              "shoot,numeric_shoot,terminal_error,candidate_rhs,candidate_flow_rhs,candidate_shoot,"
              "candidate_terminal_error,fallback_queries\n";
    nodes << "id,n,method,index,t,q,derivative\n";
    metrics << "id,n,method,status,end,error,comparable,impact,risk,drift,terminal,cost,exposure,"
               "time_exposure,square,min_q,max_q,min_v,max_v,quad_delta,buying,short,excess,cost_"
               "gap,extra_exposure,extra_square\n";
    paths << "id,n,method,t,status,q,v,at_terminal\n";
    for (auto* s : {&problems, &grids, &builds, &nodes, &metrics, &paths})
        *s << std::setprecision(17);
    std::map<std::tuple<double, double, double, unsigned>, unsigned> native_ids;
    unsigned problem_count{}, build_count{}, node_count{}, metric_count{}, path_count{},
        native_rows{};
    hm::Workspace w{};
    for_each_comparison([&](unsigned id, unsigned family, unsigned mandate, double amplitude,
                            const hm::Scenario& s) {
        problem_count = id;
        problems << id << ',' << family << ',' << mandate << ',' << amplitude << ',' << s.eta << ','
                 << s.risk << ',' << s.terminal << ',' << s.inventory << ',' << s.horizon << ','
                 << s.model_begin << ',' << s.model_end << ',' << s.truth_begin << ','
                 << s.truth_end << ',' << s.target << '\n';
        for (unsigned n : {16U, 32U, 64U, 128U}) {
            const auto input = native_input(s, n);
            if (!input.ready)
                throw std::runtime_error("native");
            const auto key = std::tuple{s.eta, s.risk, s.terminal, n};
            auto it = native_ids.find(key);
            if (it == native_ids.end()) {
                const unsigned g = static_cast<unsigned>(native_ids.size() + 1);
                it = native_ids.emplace(key, g).first;
                for (unsigned i = 0; i <= n; ++i) {
                    grids << g << ',' << n << ',' << i << ',' << input.exact[i] << ','
                          << input.rk4[i] << '\n';
                    ++native_rows;
                }
            }
            const auto b = hm::build(
                w, {s, std::span(input.exact).first(n + 1), std::span(input.rk4).first(n + 1)});
            if (b.status != Status::ok)
                throw std::runtime_error("build");
            ++build_count;
            builds << id << ',' << n << ',' << it->second << ',' << unsigned(b.status) << ','
                   << b.rhs << ',' << b.exact_raw_terminal << ',' << b.rk4_raw_terminal << ','
                   << b.exact_scale << ',' << b.rk4_scale << ',' << b.model_shoot << ','
                   << b.truth_shoot << ',' << b.rk4_shoot << ',' << b.rk4_terminal_error << ','
                   << b.candidate_rhs << ',' << b.candidate_flow_rhs << ',' << b.candidate_shoot
                   << ',' << b.candidate_terminal_error << ',' << b.candidate_fallback_queries
                   << '\n';
            unsigned index{};
            for (const auto& c : w.candidate_coefficients())
                coefficients << id << ',' << n << ',' << index++ << ',' << c.time << ',' << c.a
                             << ',' << c.b << ',' << c.da << ',' << c.db << '\n';
            for (unsigned method : {6U, 8U}) {
                index = 0;
                const auto span = method == 6 ? w.nodes() : w.replay_nodes();
                for (const auto& node : span) {
                    nodes << id << ',' << n << ',' << method << ',' << index++ << ',' << node.time
                          << ',' << node.inventory << ',' << node.derivative << '\n';
                    ++node_count;
                }
            }
            std::array<hm::Metrics, 9> values{};
            for (unsigned m = 0; m < 9; ++m) {
                values[m] = hm::measure(w, static_cast<hm::Method>(m));
                if (values[m].status != Status::ok)
                    throw std::runtime_error("metrics");
            }
            for (unsigned m = 0; m < 9; ++m) {
                const auto& v = values[m];
                metrics << id << ',' << n << ',' << m << ',' << unsigned(v.status) << ','
                        << v.terminal_inventory << ',' << v.terminal_error << ',' << v.comparable
                        << ',' << v.impact << ',' << v.risk << ',' << v.drift << ',' << v.terminal
                        << ',' << v.objective << ',' << v.exposure << ',' << v.time_exposure << ','
                        << v.inventory_square_time << ',' << v.minimum_inventory << ','
                        << v.maximum_inventory << ',' << v.minimum_rate << ',' << v.maximum_rate
                        << ',' << v.quadrature_delta << ',' << v.sampled_buying << ','
                        << v.sampled_short << ',' << v.sampled_excess_inventory << ',';
                if (v.comparable)
                    metrics << v.objective - values[7].objective;
                metrics << ',';
                if (v.comparable)
                    metrics << v.exposure - values[2].exposure;
                metrics << ',';
                if (v.comparable)
                    metrics << v.inventory_square_time - values[2].inventory_square_time;
                metrics << '\n';
                ++metric_count;
                for (unsigned j = 0; j <= 20; ++j) {
                    constexpr std::array<double, 4> off_grid{.137, .413, .827, .99};
                    const double t =
                        s.horizon * (j <= 16 ? static_cast<double>(j) / 16 : off_grid[j - 17]);
                    const auto p = hm::sample(w, static_cast<hm::Method>(m), t);
                    if (p.status != Status::ok)
                        throw std::runtime_error("path");
                    paths << id << ',' << n << ',' << m << ',' << t << ',' << unsigned(p.status)
                          << ',' << p.inventory << ',' << p.rate << ',' << p.at_terminal << '\n';
                    ++path_count;
                }
            }
        }
    });
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"problems\":" << problem_count
         << ",\"builds\":" << build_count << ",\"nodes\":" << node_count
         << ",\"metrics\":" << metric_count << ",\"path_reads\":" << path_count
         << ",\"native_grids\":" << native_ids.size() << ",\"native_rows\":" << native_rows
         << ",\"scope\":\"constant eta/risk, affine physical model/truth drift, common terminal "
            "stock. Native raw policies exported separately from explicit endpoint-matched "
            "wrappers. Signed research trajectories, no execution or market qualification\"}\n";
}
void benchmark() {
    hm::Workspace w{};
    hm::Scenario s{.25, .5, 2, 1, 1, .5, 0, .5, 0, 0};
    auto input = native_input(s, 64);
    if (!input.ready)
        throw std::runtime_error("native benchmark");
    constexpr unsigned builds = 1024, queries = 65536;
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < builds; ++i) {
        auto b =
            hm::build(w, {s, std::span(input.exact).first(65), std::span(input.rk4).first(65)});
        if (b.status != Status::ok)
            throw std::runtime_error("build benchmark");
        checksum += b.rk4_shoot;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < queries; ++i) {
        auto p = hm::sample(w, hm::Method::informed_rk4, static_cast<double>(i % 1024) / 1024);
        checksum += p.inventory + p.rate;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"builds\":" << builds << ",\"queries\":" << queries << ",\"mean_build_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / builds
              << ",\"mean_query_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / queries
              << ",\"workspace_bytes\":" << sizeof(hm::Workspace)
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
