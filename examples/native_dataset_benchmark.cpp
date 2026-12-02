#include "../scenarios/native_dataset_fixture.hpp"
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
    constexpr std::size_t count = 20000;
    std::vector<native_dataset::Frame> storage(count);
    native_dataset::Tape tape({1, 1, 1}, {{10000}, {10000000}}, storage);
    NativeLabels labels(count);
    std::vector<std::uint64_t> times(count);
    provenance::Sha256 hash;
    tape.snapshot(1, {999999999});
    counting = true;
    for (std::size_t n = 0; n < count; ++n) {
        const auto start = Clock::now();
        const auto t = 1000000000 + static_cast<std::uint64_t>(n) * 1000000;
        if (n == count / 2)
            tape.snapshot(n + 2, {t - 1});
        Observation q{{{1, 1, 1}, n + 1, {t}, {t}, Quality::valid, true},
                      {99990000},
                      {100010000},
                      {static_cast<std::int64_t>(700 + n % 100)},
                      {300}};
        tape.observe(n + 2, n * 2 + 1, q, {t});
        const auto b = native_dataset::encode(tape.frames().back());
        if (!b)
            return 1;
        if (hash.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                         b.value.size}) != Status::ok)
            return 2;
        times[n] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    }
    const auto before = Clock::now();
    const auto built = labels.make(tape.frames(), {UINT64_MAX});
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - before).count();
    counting = false;
    if (!built || tape.status() != Status::ok)
        return 3;
    std::size_t mature{};
    for (const auto& row : labels.rows)
        mature += row.status == data::LabelStatus::mature;
    std::sort(times.begin(), times.end());
    std::cout << "{\"source_hash\":\"" << source_hash << "\",\"frames\":" << count
              << ",\"mature\":" << mature << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"p50_ns\":" << times[count / 2] << ",\"p99_ns\":" << times[count * 99 / 100]
              << ",\"labels_total_ns\":" << elapsed << ",\"frames_sha256\":\""
              << provenance::hex(hash.finish())
              << "\",\"scope\":\"shared history, tape, canonical codec and SHA; linear batch "
                 "labels; excludes native M1-M5, WAL and export IO\"}\n";
    return allocations.load() == 0 && mature == count - 6 ? 0 : 4;
}
