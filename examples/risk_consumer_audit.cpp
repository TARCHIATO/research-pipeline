#include "../scenarios/consumer_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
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

namespace rc = research::risk_consumer;
namespace {
void oracle(const std::filesystem::path& dir) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output exists");
    std::filesystem::create_directories(dir);
    std::ofstream profiles(dir / "profiles.csv"), rows(dir / "intents.csv"),
        outcomes(dir / "reservations.csv");
    profiles << "id,q,paced,sigma,volume,pending,offset\n";
    outcomes << "id,attempted,status,position,cash,pending_buy,pending_sell,quota\n";
    consumer_row(rows, 0, {}, {}, true);
    unsigned ready{};
    for_each_state([&](unsigned id, std::int64_t q, bool paced, std::int64_t sigma,
                       std::int64_t volume, bool pending, std::uint64_t offset) {
        RiskDriver d(state_config(paced));
        state_seed(d, q, pending);
        state_update(d, sigma, volume);
        if (offset) {
            d.time += offset - 1;
            d.fact(EventKind::timer, 0);
        }
        profiles << id << ',' << q << ',' << paced << ',' << sigma << ',' << volume << ','
                 << pending << ',' << offset << '\n';
        const auto f = consumer_frame(d.core(), {d.time + 1});
        const auto p = rc::prepare(f, {10, {1}});
        consumer_row(rows, id, f, p);
        const bool attempted = p.reason == rc::Reason::ready;
        if (attempted) {
            d.submit(10, p.side == Side::buy ? p.quantity.value : -p.quantity.value);
            ++ready;
        }
        const auto a = d.core().account();
        outcomes << id << ',' << attempted << ',' << unsigned(d.core().last_outcome().status) << ','
                 << a.position.value << ',' << a.cash.value << ',' << a.pending_buy.value << ','
                 << a.pending_sell.value << ',' << d.core().risk_state().quota_used.value << '\n';
    });
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"profiles\":" << state_profile_count
         << ",\"ready\":" << ready
         << ",\"scope\":\"public deterministic consumer plumbing; existing C01/M5 suggestion; not "
            "D02 MPC or economic qualification\"}\n";
}
void benchmark() {
    RiskDriver d(state_config(false));
    state_seed(d, 0, false);
    auto f = consumer_frame(d.core(), {d.time + 1});
    const auto p = rc::prepare(f, {1, {1}});
    if (p.reason != rc::Reason::ready)
        throw std::runtime_error("benchmark seed");
    constexpr unsigned n = 65536;
    std::uint64_t checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        auto intent = rc::prepare(f, {1, {1}});
        checksum += static_cast<std::uint64_t>(intent.quantity.value);
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto c = rc::validate(f, p);
        checksum += static_cast<unsigned>(c.reason) + 1;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"queries\":" << n << ",\"checks\":" << n << ",\"mean_prepare_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / n
              << ",\"mean_validate_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / n
              << ",\"frame_bytes\":" << sizeof(rc::Frame)
              << ",\"intent_bytes\":" << sizeof(rc::Intent)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"pure consumer only; excludes snapshot collection, WAL fsync, native "
                 "computation and handoff\"}\n";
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
