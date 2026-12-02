#include "../scenarios/oracle_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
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
        solutions(dir / "solutions.csv"), arithmetic(dir / "arithmetic.csv"),
        budgets(dir / "budgets.csv");
    profiles << "id,family,count,terminal,query,inventory,atol,rtol,budget\n";
    knots << "id,index,time,eta,risk,drift\n";
    oracle_row(solutions, 0, {}, true);
    unsigned count{};
    for_each_oracle([&](unsigned id, const OracleCase& c) {
        auto r = oracle_request(c);
        auto s = ho::solve(r);
        if (s.status != Status::ok)
            throw std::runtime_error("profile " + std::to_string(id));
        profiles << std::setprecision(17) << id << ',' << c.family << ',' << c.count << ','
                 << c.terminal << ',' << c.query << ',' << c.inventory << ','
                 << r.absolute_tolerance << ',' << r.relative_tolerance << ',' << r.rhs_budget
                 << '\n';
        for (std::size_t i = 0; i < c.count; ++i) {
            const auto& k = c.knots[i];
            knots << std::setprecision(17) << id << ',' << i << ',' << k.time << ',' << k.eta << ','
                  << k.risk << ',' << k.drift << '\n';
        }
        oracle_row(solutions, id, s);
        count = id;
    });
    arithmetic << "id,a_hi,a_lo,b_hi,b_lo,sum_hi,sum_lo,difference_hi,difference_lo,product_hi,"
                  "product_lo,quotient_hi,quotient_lo\n";
    unsigned index{};
    for (double a : {1e-12, .1, 1.0, 1e12, -1e12})
        for (double b : {1e-12, .1, 1.0, 1e12, -1e12}) {
            const auto x = hd::normalized(a, a * 1e-20), y = hd::normalized(b, b * 3e-20);
            arithmetic << std::setprecision(17) << ++index;
            for (auto z : {x, y, hd::add(x, y), hd::sub(x, y), hd::mul(x, y), hd::div(x, y)})
                arithmetic << ',' << z.high << ',' << z.low;
            arithmetic << '\n';
        }
    budgets << "budget,status,reason,rhs,a_hi,a_lo\n";
    auto c = variable_oracle(4);
    for (auto budget : {1U, 7U, 33U, 128U}) {
        auto r = oracle_request(c);
        r.rhs_budget = budget;
        const auto s = ho::solve(r);
        budgets << budget << ',' << unsigned(s.status) << ',' << unsigned(s.reason) << ','
                << s.rhs_evaluations << ',' << s.a.high << ',' << s.a.low << '\n';
    }
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"profiles\":" << count
         << ",\"scope\":\"offline high precision piecewise affine informed HJB reference; local "
            "extrapolation error test and finite RHS budget; no controller or account "
            "authorization\"}\n";
}
void benchmark() {
    auto c = variable_oracle(4);
    c.inventory = 2;
    const auto r = oracle_request(c);
    constexpr unsigned n = 1024;
    std::uint64_t rhs{};
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto s = ho::solve(r);
        if (s.status != Status::ok)
            throw std::runtime_error("benchmark");
        rhs += s.rhs_evaluations;
        checksum += scalar(s.value);
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"queries\":" << n << ",\"rhs_evaluations\":" << rhs << ",\"mean_query_ns\":"
              << std::chrono::duration<double, std::nano>(end - begin).count() / n
              << ",\"solution_bytes\":" << sizeof(ho::Solution)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"offline variable coefficient oracle only; no market data, WAL or "
                 "live control\"}\n";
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
