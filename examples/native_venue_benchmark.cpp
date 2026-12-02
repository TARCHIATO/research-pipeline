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
    namespace nv = research::native_venue;
    namespace ns = research::native_scenario;
    nv::Config config{};
    config.latency = {1};
    auto venue = std::make_unique<nv::Venue>(config);
    ns::Generator generator(ns::PublicId{});
    ns::Quote q{};
    for (unsigned n = 0; n < ns::warmup; ++n) {
        q = generator.next().value;
        if (venue->publish(q) != Status::ok)
            return 1;
    }
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    std::uint64_t facts_count{};
    counting = true;
    for (std::uint64_t id = 1; id <= nv::capacity; ++id) {
        ++q.tick;
        q.segment = ns::Segment::score;
        q.event.value += ns::cadence;
        q.available.value += ns::cadence;
        q.bid = 9999;
        q.ask = 10001;
        q.bid_size = 1000;
        q.ask_size = 100;
        q.executed_bid = 5;
        q.executed_ask = 5;
        if (venue->publish(q) != Status::ok)
            return 1;
        DispatchCommand c{};
        c.attempt = c.reference = id;
        c.payload_hash = id + 17;
        c.order = {id, 1, config.identity, Side::buy, {1}, {q.available.value + 1}, 0};
        c.limit = {100100000};
        c.maximum_fee_per_asset = {1000};
        c.valid_until = {q.available.value + 100};
        if (venue->receive(c, c.order.sent) != Status::ok)
            return 1;
        auto out = venue->settle(venue->next_due().value);
        if (!out)
            return 1;
        auto facts = nv::facts(out.value, (id - 1) * 3 + 1);
        if (!facts)
            return 1;
        for (std::size_t n = 0; n < facts.value.size; ++n)
            if (!encode_event(facts.value.events[n]))
                return 1;
        facts_count += facts.value.size;
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    counting = false;
    std::cout << "{\"source_hash\":\"" << source_hash << "\",\"samples\":" << nv::capacity
              << ",\"facts\":" << facts_count
              << ",\"filled_quantity\":" << venue->view().filled_quantity
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"total_ns\":" << elapsed
              << ",\"scope\":\"venue market admission settlement and existing-event codecs; "
                 "excludes construction generator runtime IO\"}\n";
    return allocations.load() == 0 && venue->view().completed == nv::capacity &&
                   venue->view().filled_quantity == nv::capacity && facts_count == 3 * nv::capacity
               ? 0
               : 2;
}
