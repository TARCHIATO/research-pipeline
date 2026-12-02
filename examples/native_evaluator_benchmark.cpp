#include "../scenarios/evaluator_fixture.hpp"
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
    auto config = qualification::financed_actor_config();
    native_evaluator::Runner actor(config);
    qualification::CloseoutQuotes generator(qualification::ExitCase::short_position);
    for (unsigned n = 0; n < native_scenario::warmup; ++n)
        if (actor.step(generator.next()) != Status::ok)
            return 1;
    using Clock = std::chrono::steady_clock;
    std::int64_t total{};
    for (unsigned n = 0; n < native_scenario::score + native_scenario::liquidation; ++n) {
        auto q = generator.next();
        counting = true;
        auto start = Clock::now();
        auto status = actor.step(q);
        total += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        counting = false;
        if (status != Status::ok)
            return 1;
    }
    auto summary = actor.finish();
    auto state = actor.actor().view();
    std::cout << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":15000,\"orders\":" << state.submits
              << ",\"settlements\":" << state.settlements
              << ",\"liquidation_submits\":" << state.liquidation_submits
              << ",\"cash_postings\":" << state.cash_postings
              << ",\"financing\":" << state.financing.value
              << ",\"return_defined\":" << summary.return_defined
              << ",\"cpp_dynamic_allocations\":" << allocations.load() << ",\"total_ns\":" << total
              << ",\"scope\":\"evaluated financed closeout actor step including M1 Forecast C02 "
                 "guards outbox "
                 "and venue; "
                 "excludes construction warmup generator observer IO and finish\"}\n";
    return allocations.load() ? 1 : 0;
}
