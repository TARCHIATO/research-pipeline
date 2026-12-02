#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <type_traits>

namespace macro_scale_bridge {

/** Return the library version without allocating. */
[[nodiscard]] std::string_view library_version() noexcept;

inline constexpr std::size_t kCacheLineBytes = 64U;
inline constexpr std::size_t kHistoryCapacity = 1U << 23U;
inline constexpr std::size_t kHistoryMask = kHistoryCapacity - 1U;
inline constexpr std::size_t kQueueCapacity = 1U << 16U;
inline constexpr std::size_t kMicroWindow = 100U;
inline constexpr std::size_t kRobustLagCap = 32U;

inline constexpr std::array<std::size_t, 16U> kVarianceHorizons{
    2U, 4U, 8U, 16U, 32U, 64U, 128U, 256U,
    512U, 1024U, 2048U, 4096U, 8192U, 16384U, 32768U, 65536U};

inline constexpr std::size_t kMaximumHorizon = kVarianceHorizons.back();
inline constexpr std::size_t kWarmupTicks = kMicroWindow + kMaximumHorizon;

[[nodiscard]] consteval bool is_power_of_two(const std::size_t value) noexcept {
    return value != 0U && (value & (value - 1U)) == 0U;
}

static_assert(is_power_of_two(kHistoryCapacity));
static_assert(is_power_of_two(kQueueCapacity));

enum class Direction : std::uint8_t {
    SIGNAL_LONG,
    SIGNAL_SHORT,
    NOISE_REGIME,
};

enum class VolatilitySignal : std::uint8_t {
    BUY_VOLATILITY,
    SELL_VOLATILITY,
    NEUTRAL,
};

enum class EngineStatus : std::uint8_t {
    NOT_READY,
    READY,
    INVALID_INPUT,
    RESET_AFTER_GAP,
};

/** Cache-line-sized input; price, density summaries and monotone nanosecond timestamp. */
struct alignas(kCacheLineBytes) KineticState final {
    double mid_price{};
    double rho_bid{};
    double rho_ask{};
    double tr_sigma_lob{};
    double implied_vol{};
    std::int64_t timestamp_ns{};
    std::array<std::byte, 16U> reserved{};
};

/** Derived horizon, direction and volatility diagnostics; inspect status before use. */
struct alignas(kCacheLineBytes) MacroSignal final {
    std::int64_t timestamp_ns{};
    double tau_star_ms{};
    double mu_macro{};
    double delta_sigma{};
    double discrepancy{};
    double sigma_realized{};
    Direction direction{Direction::NOISE_REGIME};
    VolatilitySignal volatility{VolatilitySignal::NEUTRAL};
    EngineStatus status{EngineStatus::NOT_READY};
    std::array<std::byte, 13U> reserved{};
};

/** Sampling-clock, horizon, significance and gap-reset assumptions for the estimator. */
struct alignas(kCacheLineBytes) EngineConfig final {
    double c0{5000.0};
    double tau_min_ms{100.0};
    double tau_max_ms{60000.0};
    double tau_denominator_epsilon{1.0e-6};
    double micro_variance_floor{1.0e-12};
    double noise_base{0.05};
    double directional_threshold{2.0};
    double volatility_threshold{0.02};
    double trading_seconds_per_year{5896800.0};
    std::int64_t reset_gap_ns{5'000'000'000LL};
    std::uint32_t volatility_cooldown_ticks{10U};
};

struct EngineDiagnostics final {
    std::uint64_t accepted_ticks{};
    std::uint64_t rejected_ticks{};
    std::uint64_t gap_resets{};
    std::uint64_t session_resets{};
};

static_assert(sizeof(KineticState) == kCacheLineBytes);
static_assert(sizeof(MacroSignal) == kCacheLineBytes);
static_assert(alignof(KineticState) == kCacheLineBytes);
static_assert(alignof(MacroSignal) == kCacheLineBytes);
static_assert(std::is_trivially_copyable_v<KineticState>);
static_assert(std::is_trivially_copyable_v<MacroSignal>);

template <typename T, std::size_t Capacity>
/** Fixed-capacity FIFO for exactly one producer and one consumer; failed push drops no existing slot. */
class alignas(kCacheLineBytes) SpscBoundedQueue final {
    static_assert(is_power_of_two(Capacity), "Capacity must be a power of two");
    static_assert(
        Capacity <= std::numeric_limits<std::size_t>::max() / 2U,
        "Capacity must preserve unambiguous monotonic-index distance");
    static_assert(std::is_nothrow_copy_assignable_v<T>,
                  "The SPSC payload must be nothrow copy assignable");
    static_assert(std::atomic<std::size_t>::is_always_lock_free,
                  "SPSC indices must be lock-free on the target platform");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "SPSC diagnostics must be lock-free on the target platform");

public:
    SpscBoundedQueue() noexcept = default;
    SpscBoundedQueue(const SpscBoundedQueue&) = delete;
    SpscBoundedQueue& operator=(const SpscBoundedQueue&) = delete;

    /** Publish one value in O(1); return false at capacity without blocking. */
    [[nodiscard]] bool try_push(const T& value) noexcept {
        const auto head = producer_.head.load(std::memory_order_relaxed);
        const auto tail = consumer_.tail.load(std::memory_order_acquire);
        if ((head - tail) == Capacity) {
            producer_.drops.fetch_add(1U, std::memory_order_relaxed);
            return false;
        }

        slots_[head & kMask] = value;
        producer_.head.store(head + 1U, std::memory_order_release);
        return true;
    }

    /** Copy one published value in O(1); return false when no slot is available. */
    [[nodiscard]] bool try_pop(T& value) noexcept {
        const auto tail = consumer_.tail.load(std::memory_order_relaxed);
        const auto head = producer_.head.load(std::memory_order_acquire);
        if (tail == head) {
            return false;
        }

        value = slots_[tail & kMask];
        consumer_.tail.store(tail + 1U, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::uint64_t dropped_count() const noexcept {
        return producer_.drops.load(std::memory_order_relaxed);
    }

private:
    static constexpr std::size_t kMask = Capacity - 1U;

    struct alignas(kCacheLineBytes) ProducerState final {
        std::atomic<std::size_t> head{0U};
        std::atomic<std::uint64_t> drops{0U};
    };

    struct alignas(kCacheLineBytes) ConsumerState final {
        std::atomic<std::size_t> tail{0U};
    };

    std::array<T, Capacity> slots_{};
    ProducerState producer_{};
    ConsumerState consumer_{};
};

using KineticStateQueue = SpscBoundedQueue<KineticState, kQueueCapacity>;

/** Stateful rolling estimator; constructor allocates history, on_tick reuses bounded storage. */
class FilteredMartingaleEngine final {
public:
    explicit FilteredMartingaleEngine(EngineConfig config = {});
    ~FilteredMartingaleEngine() noexcept;

    FilteredMartingaleEngine(const FilteredMartingaleEngine&) = delete;
    FilteredMartingaleEngine& operator=(const FilteredMartingaleEngine&) = delete;
    FilteredMartingaleEngine(FilteredMartingaleEngine&&) = delete;
    FilteredMartingaleEngine& operator=(FilteredMartingaleEngine&&) = delete;

    /** Admit a timestamped state and return diagnostics; invalid input does not imply a trading signal. */
    [[nodiscard]] MacroSignal on_tick(const KineticState& state) noexcept;
    /** Discard prior-session analytic history before admitting a new independent session. */
    void reset_session() noexcept;

    /** Return the immutable configuration owned by this estimator. */
    [[nodiscard]] const EngineConfig& config() const noexcept;
    /** Return accepted/rejected input and reset counters. */
    [[nodiscard]] EngineDiagnostics diagnostics() const noexcept;
    /** Return the retained history length, bounded by the fixed capacity. */
    [[nodiscard]] std::size_t history_size() const noexcept;
    [[nodiscard]] static constexpr std::size_t storage_bytes_upper_bound() noexcept {
        return (2U * sizeof(double) + sizeof(std::int64_t)) * kHistoryCapacity +
               128U * 1024U;
    }

private:
    struct Storage;

    EngineConfig config_{};
    std::unique_ptr<Storage> storage_{};
};

static_assert(FilteredMartingaleEngine::storage_bytes_upper_bound() <
              500U * 1024U * 1024U);

}  // namespace macro_scale_bridge
