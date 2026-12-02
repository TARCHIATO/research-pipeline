#include "../scenarios/native_protocol_fixture.hpp"
#include "research/build.hpp"
#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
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
    using namespace research::qualification;
    using Clock = std::chrono::steady_clock;
    const auto records = protocol_records();
    constexpr std::size_t repetitions = 1000;
    std::uint64_t checksum{};
    counting = true;
    const auto before = Clock::now();
    for (std::size_t n = 0; n < repetitions; ++n) {
        np::Machine machine;
        for (const auto& r : records) {
            const auto encoded = np::encode_record(r);
            if (!encoded || np::decode_record(encoded.value.view()).status != Status::ok ||
                machine.apply(r) != Status::ok)
                return 1;
        }
        checksum += machine.state().completed;
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - before).count();
    counting = false;
    std::cout << "{\"source_hash\":\"" << source_hash << "\",\"repetitions\":" << repetitions
              << ",\"records_per_run\":" << records.size() << ",\"total_ns\":" << elapsed
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"checksum\":" << checksum
              << ",\"scope\":\"bounded protocol machine and record codec; excludes filesystem, "
                 "crypto key derivation and any market simulation\"}\n";
    return allocations.load() == 0 && checksum == 180 * repetitions ? 0 : 2;
}
