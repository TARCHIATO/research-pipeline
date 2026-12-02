#include "research/build.hpp"
#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
#include "research/native_scenario.hpp"
#include "research/session.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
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
int main() {
    using namespace research;
    namespace ns = research::native_scenario;
    using Clock = std::chrono::steady_clock;
    std::array<std::unique_ptr<ns::Generator>, 8> generators;
    for (unsigned f = 0; f < 8; ++f)
        generators[f] = std::make_unique<ns::Generator>(
            ns::PublicId{static_cast<ns::Family>(f), 0, {1000000000}});
    std::uint64_t checksum{}, samples{};
    const auto start = Clock::now();
    counting = true;
    for (auto& generator : generators)
        for (unsigned n = 0; n < ns::total; ++n) {
            const auto q = generator->next();
            if (!q)
                return 1;
            const auto b = ns::encode(q.value);
            if (!b || !ns::decode(b.value.view()))
                return 1;
            checksum += static_cast<std::uint64_t>(q.value.ask - q.value.bid);
            ++samples;
        }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    counting = false;
    const auto generator_allocations = allocations.load();
    auto native = std::make_unique<ns::Emitter>(ns::PublicId{});
    ns::Generator stream(ns::PublicId{});
    (void)native->snapshot();
    allocations = 0;
    const auto native_begin = Clock::now();
    counting = true;
    for (unsigned n = 0; n < ns::total; ++n) {
        auto input = native->append(stream.next().value);
        input.sequence = static_cast<std::uint64_t>(n) + 2;
        if (!encode_source_input(input))
            return 1;
    }
    const auto native_elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - native_begin).count();
    counting = false;
    std::cout << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
              << provenance::hex(provenance::sha256(ns::contract)) << "\",\"samples\":" << samples
              << ",\"total_ns\":" << elapsed
              << ",\"cpp_dynamic_allocations\":" << generator_allocations
              << ",\"native_source_samples\":" << ns::total
              << ",\"native_source_total_ns\":" << native_elapsed
              << ",\"native_source_dynamic_allocations\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"public generator/codec and separately M1 emitter/source codec; "
                 "excludes runtime and IO\"}\n";
    return generator_allocations == 0 && checksum == 1332776 && samples == 8ULL * ns::total ? 0 : 2;
}
