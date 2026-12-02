#include "../scenarios/observed_risk_fixture.hpp"
#include "research/build.hpp"
#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
#include "research/native_venue.hpp"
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
    qualification::ObservedFixture f;
    if (f.plan().status != Status::ok)
        return 1;
    f.next();
    if (f.plan().status != Status::ok)
        return 1;
    auto market = f.market;
    auto observation = f.quote;
    auto event = f.event;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    counting = true;
    for (unsigned n = 0; n < 4096; ++n) {
        ++market.sequence;
        market.available.value += 1000000;
        market.clock.received = market.available;
        for (std::size_t k = 0; k < market.count; ++k) {
            auto& e = market.events[k];
            e.kinetic_sequence += market.count;
            e.feed_sequence += market.count;
            e.exchange_timestamp += 1000000;
            e.capture_timestamp += 1000000;
            e.receive_timestamp += 1000000;
            market.clock.raw_source[k].value += 1000000;
        }
        observation.stamp.sequence++;
        observation.stamp.available = market.available;
        observation.stamp.exchange.value += 1000000;
        event += 2;
        auto plan = f.collector.prepare(market, observation, event, true);
        if (plan.status != Status::ok || !plan.emit || plan.input.risk_interval_volume.value != 1)
            return 1;
    }
    counting = false;
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    std::cout << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":4096,\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"total_ns\":" << ns
              << ",\"scope\":\"collector validation canonical source codec SHA256 and fixed input "
                 "advancement; excludes construction M1 runtime producer and IO\"}\n";
    return allocations.load() ? 1 : 0;
}
