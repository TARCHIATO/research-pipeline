#ifndef CORE_LATENCY_PROFILER_H
#define CORE_LATENCY_PROFILER_H

#include <array>
#include <atomic>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string_view>

#include "utils/Rdtsc.h"

namespace core {

// Logical stages measured across the market-data processing pipeline.
enum class LatencyStage : uint8_t { PARSE, DECODE, BOOK_UPDATE, PUBLISH, END_TO_END, COUNT };

class LatencyProfiler {
public:
    static constexpr std::size_t STAGE_COUNT = static_cast<std::size_t>(LatencyStage::COUNT);
    static constexpr std::size_t BUCKET_COUNT = 64;

    // Immutable reporting snapshot detached from live atomic counters.
    struct Snapshot {
        uint64_t count = 0;
        uint64_t total_cycles = 0;
        uint64_t min_cycles = 0;
        uint64_t max_cycles = 0;
        std::array<uint64_t, BUCKET_COUNT> buckets{};
    };

    // Lock-free statistics update suitable for hot-path instrumentation.
    void record(LatencyStage stage, uint64_t cycles) noexcept {
        const std::size_t s = static_cast<std::size_t>(stage);
        Stage& dst = stages_[s];
        dst.count.fetch_add(1, std::memory_order_relaxed);
        dst.total_cycles.fetch_add(cycles, std::memory_order_relaxed);
        uint64_t old_min = dst.min_cycles.load(std::memory_order_relaxed);
        while ((old_min == 0 || cycles < old_min) &&
               !dst.min_cycles.compare_exchange_weak(old_min, cycles, std::memory_order_relaxed)) {}
        uint64_t old_max = dst.max_cycles.load(std::memory_order_relaxed);
        while (cycles > old_max &&
               !dst.max_cycles.compare_exchange_weak(old_max, cycles, std::memory_order_relaxed)) {}

        // Log2 histogram used for lightweight percentile estimation.
        const double ns = util::RdtscClock::cycles_to_ns(cycles);
        std::size_t bucket = 0;
        uint64_t bound = 1;
        while (bucket + 1 < BUCKET_COUNT && ns >= static_cast<double>(bound)) {
            bound <<= 1;
            ++bucket;
        }
        dst.buckets[bucket].fetch_add(1, std::memory_order_relaxed);
    }

    bool enabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }
    void set_enabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }

    void reset() noexcept {
        for (auto& stage : stages_) {
            stage.count.store(0, std::memory_order_relaxed);
            stage.total_cycles.store(0, std::memory_order_relaxed);
            stage.min_cycles.store(0, std::memory_order_relaxed);
            stage.max_cycles.store(0, std::memory_order_relaxed);
            for (auto& bucket : stage.buckets) bucket.store(0, std::memory_order_relaxed);
        }
    }

    // Materializes a consistent reporting view of one pipeline stage.
    Snapshot snapshot(LatencyStage stage) const noexcept {
        const Stage& src = stages_[static_cast<std::size_t>(stage)];
        Snapshot out;
        out.count = src.count.load(std::memory_order_relaxed);
        out.total_cycles = src.total_cycles.load(std::memory_order_relaxed);
        out.min_cycles = src.min_cycles.load(std::memory_order_relaxed);
        out.max_cycles = src.max_cycles.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
            out.buckets[i] = src.buckets[i].load(std::memory_order_relaxed);
        }
        return out;
    }

    // Emits a human-readable latency summary for all instrumented stages.
    void print_report(std::ostream& out, std::string_view title) const {
        static constexpr std::array<std::string_view, STAGE_COUNT> names = {
            "parse", "decode", "book_update", "publish", "end_to_end"};
        out << "\n" << title << "\n";
        out << "  TSC frequency: " << std::fixed << std::setprecision(3)
            << util::RdtscClock::cycles_per_ns() << " cycles/ns\n";
        out << "  stage                  samples       mean       p50       p90       p99     p99.9        max\n";
        out << "  -------------------- ----------- --------- --------- --------- --------- --------- ---------\n";
        for (std::size_t i = 0; i < STAGE_COUNT; ++i) {
            print_stage(out, names[i], snapshot(static_cast<LatencyStage>(i)));
        }
        out << "\n  Inclusive pipeline view:\n"
            << "    parse       = Ethernet/IP/UDP + Mold validation (packet boundary)\n"
            << "    decode      = ITCH dispatch and field decoding\n"
            << "    book_update = LobEngine handler, including its publication enqueue\n"
            << "    publish     = publication-ring enqueue only\n"
            << "    end_to_end  = message ingress callback through ITCH/book handling\n";
    }

private:
    // Per-stage counters updated concurrently with relaxed atomics.
    struct Stage {
        std::atomic<uint64_t> count{0};
        std::atomic<uint64_t> total_cycles{0};
        std::atomic<uint64_t> min_cycles{0};
        std::atomic<uint64_t> max_cycles{0};
        std::array<std::atomic<uint64_t>, BUCKET_COUNT> buckets{};
    };

    // Approximates percentiles directly from the histogram buckets.
    static double percentile_ns(const Snapshot& s, double percentile) noexcept {
        if (s.count == 0) return 0.0;
        const uint64_t rank = static_cast<uint64_t>(percentile * static_cast<double>(s.count - 1));
        uint64_t cumulative = 0;
        for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
            cumulative += s.buckets[i];
            if (cumulative > rank) return i == 0 ? 1.0 : static_cast<double>(uint64_t{1} << i);
        }
        return static_cast<double>(uint64_t{1} << (BUCKET_COUNT - 1));
    }

    // Formats one pipeline stage in the latency report.
    static void print_stage(std::ostream& out, std::string_view name, const Snapshot& s) {
        const double mean = s.count == 0 ? 0.0 : util::RdtscClock::cycles_to_ns(s.total_cycles) / s.count;
        out << "  " << std::left << std::setw(20) << name << std::right
            << std::setw(11) << s.count << std::setw(10) << std::fixed << std::setprecision(1) << mean
            << std::setw(10) << percentile_ns(s, .50)
            << std::setw(10) << percentile_ns(s, .90)
            << std::setw(10) << percentile_ns(s, .99)
            << std::setw(10) << percentile_ns(s, .999)
            << std::setw(10) << util::RdtscClock::cycles_to_ns(s.max_cycles) << " ns\n";
    }

    // Global runtime switch for profiling instrumentation
    // Release binaries must be zero-instrumentation by default
	// Profiling is enabled explicitly by latency_profile or by a caller that accepts the additional atomics/RDTSC cost
    std::atomic<bool> enabled_{false};

    // One statistics block per measured pipeline stage.
    std::array<Stage, STAGE_COUNT> stages_{};
};

// Process-wide profiler instance.
inline LatencyProfiler& latency_profiler() {
    static LatencyProfiler profiler;
    return profiler;
}

// RAII helper recording elapsed TSC cycles on scope exit.
class ScopedLatencyTimer {
public:
#if defined(LOB_ENABLE_LATENCY_PROFILING)
    explicit ScopedLatencyTimer(LatencyStage stage) noexcept
        : stage_(stage), start_(latency_profiler().enabled() ? util::RdtscClock::start() : 0) {}

    ~ScopedLatencyTimer() {
        if (start_ != 0) latency_profiler().record(stage_, util::RdtscClock::stop() - start_);
    }

    ScopedLatencyTimer(const ScopedLatencyTimer&) = delete;
    ScopedLatencyTimer& operator=(const ScopedLatencyTimer&) = delete;

private:
    LatencyStage stage_;
    uint64_t start_;
#else
    explicit ScopedLatencyTimer(LatencyStage) noexcept {}
#endif
};

}

#endif
