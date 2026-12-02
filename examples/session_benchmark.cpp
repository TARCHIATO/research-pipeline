#include "research/build.hpp"
#include "research/session.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <new>
#include <string_view>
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
int main(int argc, char** argv) {
    using namespace research;
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--capital"))
        return 1;
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t batches = 40, warmup_cycles = 100, cycles = 500;
    std::vector<std::uint64_t> times;
    times.reserve(batches * cycles * 5);
    std::uint64_t total_ns{}, checksum{}, fills{};
    PipelineConfig config{};
    config.forecast.imbalance_coefficient = .1;
    if (argc == 2)
        config.capital = {true, {50}, {0}, 1'000'000, 500'000, 1000, 0};
    for (std::size_t batch = 0; batch < batches; ++batch) {
        auto engine = std::make_unique<SessionEngine>(config);
        std::uint64_t sequence{}, source_sequence{}, order_id{};
        Time now{1000};
        EventOutcome last{};
        const auto dispatch = [&](Event e, bool measure) {
            e.sequence = ++sequence;
            const auto start = Clock::now();
            const auto result = engine->apply(e);
            const auto end = Clock::now();
            if (result.status != Status::ok || !result.consumed)
                return false;
            if (measure) {
                const auto ns = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
                times.push_back(ns);
                total_ns += ns;
            }
            checksum ^= result.digest;
            last = result;
            return true;
        };
        for (std::size_t cycle = 0; cycle < warmup_cycles + cycles; ++cycle) {
            const bool measure = cycle >= warmup_cycles;
            counting.store(measure, std::memory_order_relaxed);
            now.value += 100;
            Event market{};
            market.available = now;
            market.kind = EventKind::observation;
            market.observation = {
                {{1, 1, 1}, ++source_sequence, now, now, Quality::valid, source_sequence == 1},
                {99'995'000},
                {100'005'000},
                cycle % 2 == 0 ? Quantity{1000} : Quantity{100},
                cycle % 2 == 0 ? Quantity{100} : Quantity{1000}};
            if (!dispatch(market, measure) || last.suggested_delta.value == 0)
                return 2;
            const auto delta = last.suggested_delta.value;
            const auto side = delta > 0 ? Side::buy : Side::sell;
            const auto quantity = delta > 0 ? delta : -delta;
            Event send{};
            send.available = {now.value + 1};
            send.kind = EventKind::submit;
            send.order = {++order_id, last.decision.id, {1, 1, 1},
                          side,       {quantity},       send.available};
            if (!dispatch(send, measure))
                return 3;
            Event transmitted{};
            transmitted.available = {now.value + 2};
            transmitted.kind = EventKind::transmitted;
            transmitted.reference = order_id;
            if (!dispatch(transmitted, measure))
                return 4;
            Event accepted{};
            accepted.available = {now.value + 3};
            accepted.kind = EventKind::accepted;
            accepted.reference = order_id;
            accepted.exchange = {now.value + 2};
            if (!dispatch(accepted, measure))
                return 5;
            Event fill{};
            fill.available = {now.value + 4};
            fill.kind = EventKind::fill;
            fill.fill = {order_id,
                         order_id,
                         {1, 1, 1},
                         {quantity},
                         side == Side::buy ? market.observation.ask : market.observation.bid,
                         {quantity * 1000},
                         {now.value + 3},
                         fill.available};
            if (!dispatch(fill, measure))
                return 6;
            counting.store(false, std::memory_order_relaxed);
        }
        fills += engine->account().fill_count;
    }
    std::sort(times.begin(), times.end());
    const auto percentile = [&](std::size_t p) { return times[(times.size() - 1) * p / 100]; };
    const auto dynamic_allocations = allocations.load();
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"scope\":\"SessionEngine.apply; no disk IO; "
                 "observation/submit/transmitted/accepted/fill\",\n  \"samples\":"
              << times.size()
              << ",\n  \"capital_enabled\":" << (config.capital.enabled ? "true" : "false")
              << ",\n  \"mean_ns\":"
              << static_cast<double>(total_ns) / static_cast<double>(times.size())
              << ",\n  \"p50_ns\":" << percentile(50) << ",\n  \"p95_ns\":" << percentile(95)
              << ",\n  \"p99_ns\":" << percentile(99) << ",\n  \"max_ns\":" << times.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << dynamic_allocations
              << ",\n  \"fills_including_warmup\":" << fills << ",\n  \"checksum\":" << checksum
              << "\n}\n";
    return dynamic_allocations == 0 ? 0 : 1;
}
