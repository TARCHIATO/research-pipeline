#include "research/build.hpp"
#include "research/ingress.hpp"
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
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t samples = 100000;
    auto book = std::make_unique<OutboxBook>();
    DispatchCommand command{};
    command.reference = 1;
    command.payload_hash = 42;
    command.order.id = 1;
    command.valid_until = {UINT64_MAX};
    DispatchRecord record{DispatchStage::prepare, 1, 12, 1, DispatchKind::order, 1, 42, 3, 4};
    SourceInput input{};
    input.kind = SourceKind::dispatch;
    input.dispatch = record;
    std::vector<std::uint64_t> timings(samples);
    std::uint64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t i = 0; i < samples; ++i) {
        const auto start = Clock::now();
        input.sequence = i + 1;
        const auto encoded = encode_source_input(input);
        const auto decoded = decode_source_input(encoded.value.view());
        if (!decoded)
            return 1;
        checksum += decoded.value.sequence;
        timings[i] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    }
    for (std::uint64_t id = 1; id <= 16384; ++id) {
        record.id = id;
        record.checked = {id};
        if (book->prepare(record, command, Status::ok, {id}, 3, 4) != Status::ok ||
            book->finish(record, {id}, 1, 3, 4) != Status::ok)
            return 2;
    }
    counting.store(false, std::memory_order_relaxed);
    double sum{};
    for (const auto t : timings)
        sum += static_cast<double>(t);
    std::sort(timings.begin(), timings.end());
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"scope\":\"dispatch encode/decode timed; 16384 prepare/finish pairs "
                 "allocation checked; no "
                 "native computation, WAL or OS wait\",\n  \"samples\":"
              << samples << ",\n  \"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\n  \"p50_ns\":" << timings[samples / 2]
              << ",\n  \"p95_ns\":" << timings[samples * 95 / 100]
              << ",\n  \"p99_ns\":" << timings[samples * 99 / 100]
              << ",\n  \"max_ns\":" << timings.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"checksum\":" << checksum << "\n}\n";
}
