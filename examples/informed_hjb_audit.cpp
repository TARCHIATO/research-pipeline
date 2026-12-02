#include "../scenarios/hjb_fixture.hpp"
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
    std::ofstream out(dir / "coefficients.csv");
    hjb_row(out, 0, {}, 0, 0, true);
    unsigned count{};
    for_each_hjb([&](unsigned id, const hj::Parameters& p, double t, double q) {
        hjb_row(out, id, p, t, q);
        count = id;
    });
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"profiles\":" << count
         << ",\"scope\":\"D01 constant coefficients and constant drift reference; unconstrained "
            "signed inventory; no forecasting calibration or order authority\"}\n";
}
void benchmark() {
    constexpr unsigned n = 65536;
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto c = hj::solve({.2, .3, .4, .7}, .25 + static_cast<double>(i % 16) / 16);
        checksum += c.a + c.b + c.c;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto c = hj::evaluate({.2, .3, .4, .7}, .25 + static_cast<double>(i % 16) / 16, 2);
        checksum += c.value + c.unconstrained_sell_rate;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"solves\":" << n << ",\"evaluations\":" << n << ",\"mean_solve_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / n
              << ",\"mean_evaluation_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / n
              << ",\"coefficients_bytes\":" << sizeof(hj::Coefficients)
              << ",\"evaluation_bytes\":" << sizeof(hj::Evaluation)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"pure closed-form constant-coefficient reference; no WAL, market "
                 "feed or runtime controller\"}\n";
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
