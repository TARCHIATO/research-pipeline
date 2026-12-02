#include <iostream>
#include <vector>
#include <numeric>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <random>
#include <iomanip>
#include <list>
#include <cassert>
#include <unordered_map>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

#include "core/LobEngine.h"
#include "utils/StableVector.h"

// ============================================================================
// ANSI COLOR CODES & FORMATTING
// ============================================================================
#define COLOR_RESET   "\033[0m"
#define COLOR_GREEN   "\033[32m"
#define COLOR_YELLOW  "\033[33m"
#define COLOR_RED     "\033[31m"
#define COLOR_CYAN    "\033[36m"
#define COLOR_BOLD    "\033[1m"

// Prevents the compiler from optimizing away unused benchmark calculations
template <typename T>
inline void do_not_optimize(T&& value) {
#if defined(__clang__) || defined(__GNUC__)
    asm volatile("" : : "r,m"(value) : "memory");
#else
    static volatile T sink;
    sink = value;
#endif
}

// ============================================================================
// HARDWARE TIMER (RDTSC) & FREQUENCY CALIBRATION
// ============================================================================
class RdtscClock {
public:
    static inline uint64_t rdtsc() {
#if defined(__x86_64__) || defined(_M_X64)
        return __rdtsc();
#else
        return static_cast<uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
#endif
    }

    // Calibrates CPU TSC frequency against steady system clock
    static double get_cycles_per_ns() {
        static double cycles_per_ns = calibrate();
        return cycles_per_ns;
    }

    static double cycles_to_ns(uint64_t cycles) {
        return static_cast<double>(cycles) / get_cycles_per_ns();
    }

private:
    static double calibrate() {
        auto start_time = std::chrono::steady_clock::now();
        uint64_t start_tsc = rdtsc();

        // Sleep/wait 100ms to measure cycle count over exact wall duration
        auto target_time = start_time + std::chrono::milliseconds(100);
        while (std::chrono::steady_clock::now() < target_time) {
#if defined(__x86_64__) || defined(_M_X64)
            _mm_pause();
#endif
        }

        auto end_time = std::chrono::steady_clock::now();
        uint64_t end_tsc = rdtsc();

        double elapsed_ns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end_time - start_time).count());
        double elapsed_cycles = static_cast<double>(end_tsc - start_tsc);

        return elapsed_cycles / elapsed_ns;
    }
};

// ============================================================================
// LATENCY HISTOGRAM & PERCENTILE CALCULATOR
// ============================================================================
class LatencyHistogram {
public:
    void record(uint64_t cycles) {
        samples_cycles.push_back(cycles);
    }

    void clear() {
        samples_cycles.clear();
    }

    struct Results {
        size_t count;
        double min_ns;
        double mean_ns;
        double p50_ns;
        double p90_ns;
        double p99_ns;
        double p99_9_ns;
        double p99_99_ns;
        double max_ns;
        double stddev_ns;
    };

    Results analyze() {
        Results r{};
        r.count = samples_cycles.size();
        if (r.count == 0) return r;

        std::vector<double> ns_samples;
        ns_samples.reserve(r.count);

        double sum = 0.0;
        for (uint64_t c : samples_cycles) {
            double ns = RdtscClock::cycles_to_ns(c);
            ns_samples.push_back(ns);
            sum += ns;
        }

        r.mean_ns = sum / static_cast<double>(r.count);

        std::sort(ns_samples.begin(), ns_samples.end());

        r.min_ns = ns_samples.front();
        r.max_ns = ns_samples.back();

        r.p50_ns = ns_samples[static_cast<size_t>(r.count * 0.50)];
        r.p90_ns = ns_samples[static_cast<size_t>(r.count * 0.90)];
        r.p99_ns = ns_samples[static_cast<size_t>(r.count * 0.99)];
        r.p99_9_ns = ns_samples[std::min(static_cast<size_t>(r.count * 0.999), r.count - 1)];
        r.p99_99_ns = ns_samples[std::min(static_cast<size_t>(r.count * 0.9999), r.count - 1)];

        double variance = 0.0;
        for (double ns : ns_samples) {
            double diff = ns - r.mean_ns;
            variance += diff * diff;
        }
        r.stddev_ns = std::sqrt(variance / static_cast<double>(r.count));

        return r;
    }

    void print_summary(const std::string& label) {
        Results r = analyze();
        std::cout << COLOR_CYAN << "  [" << label << "]" << COLOR_RESET << " (" << r.count << " samples)\n";
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "    Min:     " << std::setw(7) << r.min_ns << " ns | P50 (Med): " << std::setw(7) << r.p50_ns << " ns\n";
        std::cout << "    P90:     " << std::setw(7) << r.p90_ns << " ns | P99:       " << std::setw(7) << r.p99_ns << " ns\n";
        std::cout << "    P99.9:   " << std::setw(7) << r.p99_9_ns << " ns | P99.99:    " << std::setw(7) << r.p99_99_ns << " ns\n";
        std::cout << "    Max:     " << std::setw(7) << r.max_ns << " ns | StdDev:    " << std::setw(7) << r.stddev_ns << " ns\n\n";
    }

private:
    std::vector<uint64_t> samples_cycles;
};

// ============================================================================
// MODULE 1: SYSTEM TUNING AUDIT (RDTSC JITTER TEST)
// ============================================================================
void run_system_tuning_audit() {
    std::cout << COLOR_BOLD << "=======================================================\n";
    std::cout << "  MODULE 1: SYSTEM TUNING AUDIT (RDTSC JITTER TEST)\n";
    std::cout << "=======================================================\n" << COLOR_RESET;
    std::cout << "Measuring consecutive RDTSC calls (64 samples x 256 calls)...\n";

    constexpr size_t NUM_SAMPLES = 64;
    constexpr size_t CALLS_PER_SAMPLE = 256;

    std::vector<double> sample_durations_ns(NUM_SAMPLES);

    for (size_t s = 0; s < NUM_SAMPLES; ++s) {
        uint64_t t0 = RdtscClock::rdtsc();
        for (size_t c = 0; c < CALLS_PER_SAMPLE; ++c) {
            uint64_t dummy = RdtscClock::rdtsc();
            do_not_optimize(dummy);
        }
        uint64_t t1 = RdtscClock::rdtsc();
        sample_durations_ns[s] = RdtscClock::cycles_to_ns(t1 - t0);
    }

    double sum = std::accumulate(sample_durations_ns.begin(), sample_durations_ns.end(), 0.0);
    double mean = sum / NUM_SAMPLES;

    double sq_sum = 0.0;
    for (double d : sample_durations_ns) {
        sq_sum += (d - mean) * (d - mean);
    }
    double std_dev = std::sqrt(sq_sum / NUM_SAMPLES);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  [RESULT] Mean sample duration (256 calls): " << mean << " ns\n";
    std::cout << "  [RESULT] Sample Std Dev:                   ";

    if (std_dev < 3.0) {
        std::cout << COLOR_GREEN << std_dev << " ns (EXCELLENT - System is tightly tuned)\n" << COLOR_RESET;
    }
    else if (std_dev < 8.0) {
        std::cout << COLOR_YELLOW << std_dev << " ns (MODERATE - Minor OS jitter detected)\n" << COLOR_RESET;
    }
    else {
        std::cout << COLOR_RED << std_dev << " ns (HIGH - Untuned OS / CPU Frequency Scaling present)\n" << COLOR_RESET;
        std::cout << "  " << COLOR_YELLOW << "Tip: Disable CPU Turbo Boost / Pin threads to physical cores for HFT consistency." << COLOR_RESET << "\n";
    }
    std::cout << "\n";
}

// ============================================================================
// MODULE 2: WORKING SET SIZE (WSS) & CACHE POLLUTION TEST
// ============================================================================
void run_wss_cache_thrashing_test() {
    std::cout << COLOR_BOLD << "=======================================================\n";
    std::cout << "  MODULE 2: WSS ESTIMATION & CACHE THRASHING\n";
    std::cout << "=======================================================\n" << COLOR_RESET;

    constexpr int ELEMENTS = 100000;
    constexpr int POLLUTION_SIZE = 500;

    // Test A: StableVector under Cache Pressure
    {
        StableVector<int, 4096> sv;
        std::list<int> tmp_allocations;

        uint64_t start_cycles = RdtscClock::rdtsc();
        for (int i = 0; i < ELEMENTS; ++i) {
            for (int x = 0; x < POLLUTION_SIZE; ++x) {
                tmp_allocations.push_back(x);
            }
            sv.resize(static_cast<size_t>(i + 1));
            sv[static_cast<size_t>(i)] = i;

            if (tmp_allocations.size() > 5000) {
                tmp_allocations.clear();
            }
        }
        uint64_t end_cycles = RdtscClock::rdtsc();

        volatile long long sum = 0;
        for (std::size_t i = 0; i < sv.size(); ++i) {
            sum += sv[i];
        }
        do_not_optimize(sum);

        double total_ns = RdtscClock::cycles_to_ns(end_cycles - start_cycles);
        std::cout << COLOR_GREEN << "  [PASS] StableVector under Cache Pressure:\n" << COLOR_RESET;
        std::cout << "         Total time: " << (total_ns / 1e6) << " ms ("
            << (total_ns / ELEMENTS) << " ns/op under heavy thrashing)\n";
    }

    // Test B: Standard std::unordered_map under Cache Pressure
    {
        std::unordered_map<int, int> umap;
        std::list<int> tmp_allocations;

        uint64_t start_cycles = RdtscClock::rdtsc();
        for (int i = 0; i < ELEMENTS; ++i) {
            for (int x = 0; x < POLLUTION_SIZE; ++x) {
                tmp_allocations.push_back(x);
            }
            umap.emplace(i, i);

            if (tmp_allocations.size() > 5000) {
                tmp_allocations.clear();
            }
        }
        uint64_t end_cycles = RdtscClock::rdtsc();

        volatile long long sum = 0;
        for (const auto& pair : umap) {
            sum += pair.second;
        }
        do_not_optimize(sum);

        double total_ns = RdtscClock::cycles_to_ns(end_cycles - start_cycles);
        std::cout << COLOR_YELLOW << "  [COMP] std::unordered_map under Cache Pressure:\n" << COLOR_RESET;
        std::cout << "         Total time: " << (total_ns / 1e6) << " ms ("
            << (total_ns / ELEMENTS) << " ns/op under heavy thrashing)\n\n";
    }
}

// ============================================================================
// MODULE 3: LOB ENGINE PERCENTILE MICRO-LATENCY
// ============================================================================
void run_lob_micro_latency_benchmark() {
    std::cout << COLOR_BOLD << "=======================================================\n";
    std::cout << "  MODULE 3: LOB ENGINE OPERATION PERCENTILES (RDTSC)\n";
    std::cout << "=======================================================\n" << COLOR_RESET;

    LobEngine engine;
    const char* ticker = "NVDA    ";
    constexpr size_t WARM_OPS = 100000;

    LatencyHistogram hist_add;
    LatencyHistogram hist_exec;
    LatencyHistogram hist_cancel;
    LatencyHistogram hist_replace;

    for (size_t i = 1; i <= WARM_OPS; ++i) {
        uint64_t order_id = i;
        uint32_t price = static_cast<uint32_t>(100000 + (i % 500));

        uint64_t t0 = RdtscClock::rdtsc();
        engine.on_add_order(order_id, 'B', 100, ticker, price);
        uint64_t t1 = RdtscClock::rdtsc();
        hist_add.record(t1 - t0);

        if (i % 4 == 0) {
            uint64_t t_ex0 = RdtscClock::rdtsc();
            engine.on_order_executed(order_id, 50);
            uint64_t t_ex1 = RdtscClock::rdtsc();
            hist_exec.record(t_ex1 - t_ex0);
        }
        else if (i % 4 == 1) {
            uint64_t t_cx0 = RdtscClock::rdtsc();
            engine.on_order_cancel(order_id, 50);
            uint64_t t_cx1 = RdtscClock::rdtsc();
            hist_cancel.record(t_cx1 - t_cx0);
        }
        else if (i % 4 == 2) {
            uint64_t new_id = i + WARM_OPS * 10;
            uint64_t t_rp0 = RdtscClock::rdtsc();
            engine.on_order_replace(order_id, new_id, 100, price + 10);
            uint64_t t_rp1 = RdtscClock::rdtsc();
            hist_replace.record(t_rp1 - t_rp0);
        }
    }

    hist_add.print_summary("on_add_order Latency Distribution");
    hist_exec.print_summary("on_order_executed Latency Distribution");
    hist_cancel.print_summary("on_order_cancel Latency Distribution");
    hist_replace.print_summary("on_order_replace Latency Distribution");

    for (size_t i = 1; i <= WARM_OPS; ++i) {
        engine.on_order_delete(i);
        engine.on_order_delete(i + WARM_OPS * 10);
    }
}

// ============================================================================
// MODULE 4: REALISTIC RANDOM-WALK BURST SIMULATION
// ============================================================================
void run_random_walk_burst_benchmark() {
    std::cout << COLOR_BOLD << "=======================================================\n";
    std::cout << "  MODULE 4: RANDOM-WALK MARKET BURST SIMULATION\n";
    std::cout << "=======================================================\n" << COLOR_RESET;

    LobEngine engine;
    constexpr size_t BURST_SIZE = 200000;
    std::mt19937 rng(42);
    std::normal_distribution<double> price_delta(0.0, 5.0);

    const char* ticker = "AAPL    ";
    uint32_t current_price = 150000;

    LatencyHistogram hist_burst;

    std::cout << "Simulating " << BURST_SIZE << " burst orders with stochastic price movement...\n";

    for (size_t i = 1; i <= BURST_SIZE; ++i) {
        int delta = static_cast<int>(price_delta(rng));
        current_price = std::max(1000u, static_cast<uint32_t>(static_cast<int>(current_price) + delta));
        char side = (i % 2 == 0) ? 'B' : 'S';

        uint64_t t0 = RdtscClock::rdtsc();
        engine.on_add_order(10000000 + i, side, 100, ticker, current_price);
        uint64_t t1 = RdtscClock::rdtsc();

        hist_burst.record(t1 - t0);
    }

    hist_burst.print_summary("Random-Walk Order Insertion Under Volatility");

    for (size_t i = 1; i <= BURST_SIZE; ++i) {
        engine.on_order_delete(10000000 + i);
    }
}

// ============================================================================
// MAIN ENTRY POINT
// ============================================================================
int main() {
    std::cout << COLOR_BOLD << COLOR_CYAN;
    std::cout << "=======================================================\n";
    std::cout << "   EXHAUSTIVE LOW-LATENCY LOB ENGINE BENCHMARK SUITE    \n";
    std::cout << "=======================================================\n" << COLOR_RESET;

    std::cout << "[INFO] Calibrating CPU TSC frequency...\n";
    double cycles_per_ns = RdtscClock::get_cycles_per_ns();
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "[INFO] CPU Frequency detected: " << cycles_per_ns << " GHz ("
        << (1.0 / cycles_per_ns) << " ns/cycle)\n\n";

    try {
        run_system_tuning_audit();
        run_wss_cache_thrashing_test();
        run_lob_micro_latency_benchmark();
        run_random_walk_burst_benchmark();

        std::cout << COLOR_BOLD << COLOR_GREEN;
        std::cout << "=======================================================\n";
        std::cout << "   ALL BENCHMARK MODULES EXECUTED SUCCESSFULLY         \n";
        std::cout << "=======================================================\n" << COLOR_RESET;
    }
    catch (const std::exception& e) {
        std::cerr << COLOR_RED << "[CRITICAL ERROR] Benchmark failed with exception: "
            << e.what() << COLOR_RESET << "\n";
        return 1;
    }

    return 0;
}
