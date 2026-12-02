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
    using Clock = std::chrono::steady_clock;
    std::vector<data::LabelRow> rows;
    for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
        auto t = study::generate(study::Family::persistent_signal, study::train_seeds[i],
                                 study::Cohort::train, i, 2048, {500000});
        rows.insert(rows.end(), t.rows.begin(), t.rows.end());
    }
    const auto m = learning::fit(rows, study::configuration({500000}));
    if (!m)
        return 1;
    auto artifact = learning::encode_model(m.value);
    PipelineConfig c{};
    c.forecast.horizon = {500000};
    c.forecast.ttl = {1000000};
    c.order_latency = m.value.config.labels.latency;
    c.forecast.ambiguity = 0;
    c.capital.enabled = true;
    c.capital.max_short = {50};
    c.target.cost_per_asset = 0;
    c.fee_per_asset = {10};
    c.published_forecast = {true,
                            false,
                            81,
                            m.value.config.version,
                            128,
                            provenance::sha256(artifact),
                            m.value.config.available,
                            c.order_latency,
                            m.value.config.tick};
    learning::ForecastPublisher pub(artifact, c);
    if (!pub.ready())
        return 2;
    auto core = std::make_unique<SessionEngine>(c);
    if (!core->valid_config())
        return 3;
    data::FeatureEngine fe({m.value.config.tick, c.forecast.ttl});
    constexpr std::size_t samples = 20000;
    std::vector<std::uint64_t> timings(samples);
    std::int64_t checksum{};
    counting.store(true, std::memory_order_relaxed);
    for (std::size_t i = 0; i < samples; ++i) {
        const auto k = static_cast<std::uint64_t>(i);
        Observation q{{{1, 1, 1},
                       k + 1,
                       {21000000000 + k * 100000},
                       {21000000000 + k * 100000},
                       Quality::valid,
                       i == 0},
                      {99999900},
                      {100000100},
                      {160},
                      {40}};
        Event e{};
        e.kind = EventKind::observation;
        e.sequence = k * 2 + 1;
        e.available = q.stamp.available;
        e.observation = q;
        const auto start = Clock::now();
        auto out = core->apply(e);
        if (out.status != Status::ok)
            return 4;
        const auto feature = fe.observe(q, q.stamp.available);
        if (!feature)
            return 5;
        e = {};
        e.kind = EventKind::forecast;
        e.sequence = k * 2 + 2;
        e.available = {q.stamp.available.value + 10};
        e.forecast = pub.publish(feature.value, e.available, k * 2 + 1);
        out = core->apply(e);
        if (out.status != Status::ok || out.forecast.origin != ForecastOrigin::learned)
            return 6;
        checksum += out.decision.target.value;
        timings[i] = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    }
    counting.store(false, std::memory_order_relaxed);
    double sum{};
    for (auto n : timings)
        sum += static_cast<double>(n);
    std::sort(timings.begin(), timings.end());
    std::cout << std::setprecision(12) << "{\n  \"source_hash\":\"" << source_hash
              << "\",\n  \"scope\":\"FeatureEngine, publisher, two SessionEngine "
                 "events, C01, supervision and digests; no fitting, WAL fsync, "
                 "native engines or transport\""
              << ",\n  \"samples\":" << samples
              << ",\n  \"mean_ns\":" << sum / static_cast<double>(samples)
              << ",\n  \"p50_ns\":" << timings[samples / 2]
              << ",\n  \"p95_ns\":" << timings[samples * 95 / 100]
              << ",\n  \"p99_ns\":" << timings[samples * 99 / 100]
              << ",\n  \"max_ns\":" << timings.back()
              << ",\n  \"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\n  \"checksum\":" << checksum << "\n}\n";
    return allocations.load() == 0 ? 0 : 7;
}
