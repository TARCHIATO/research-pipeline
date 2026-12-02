#pragma once

#include "kinetic_hjb/diagnostics.hpp"
#include "kinetic_hjb/riccati.hpp"
#include "kinetic_hjb/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>

namespace kinetic_hjb {

template <std::size_t NumSteps = 64, SolverMethod Method = SolverMethod::rk4,
          UpdateCounterPolicy CounterPolicy = UpdateCounterPolicy::disabled>
/** Frozen-coefficient Riccati controller with one state producer and one rate consumer. */
class HJBExecutionEngine final {
    static_assert(NumSteps >= 2, "HJBExecutionEngine requires at least two grid nodes");
    static_assert(CounterPolicy == UpdateCounterPolicy::disabled ||
                      CounterPolicy == UpdateCounterPolicy::enabled,
                  "HJBExecutionEngine requires a valid update-counter policy");
    static_assert(std::atomic<std::uint8_t>::is_always_lock_free,
                  "SPSC publication requires a lock-free byte atomic");
    static_assert(CounterPolicy == UpdateCounterPolicy::disabled ||
                      std::atomic<std::uint64_t>::is_always_lock_free,
                  "enabled update counters require lock-free 64-bit atomics");

    using Snapshot = detail::RiccatiSnapshot<NumSteps>;
    using CounterStorage =
        std::conditional_t<CounterPolicy == UpdateCounterPolicy::enabled,
                           detail::AtomicUpdateCounters, detail::DisabledUpdateCounters>;

    static constexpr std::uint8_t dirty_mask = UINT8_C(0x80);
    static constexpr std::uint8_t index_mask = UINT8_C(0x03);
    static constexpr std::uint8_t initial_front_index = 0;
    static constexpr std::uint8_t initial_middle_index = 1;
    static constexpr std::uint8_t initial_back_index = 2;

    struct alignas(cache_line_size) ProducerState final {
        std::uint64_t last_timestamp_ns{};
        std::uint64_t next_generation{1};
        std::uint8_t back_index{initial_back_index};
        bool has_timestamp{false};
    };

    struct alignas(cache_line_size) SharedState final {
        mutable std::atomic<std::uint8_t> middle{initial_middle_index};
    };

    struct alignas(cache_line_size) ConsumerState final {
        mutable std::uint8_t front_index{initial_front_index};
    };

    static_assert(sizeof(ProducerState) == cache_line_size);
    static_assert(sizeof(SharedState) == cache_line_size);
    static_assert(sizeof(ConsumerState) == cache_line_size);

  public:
    explicit HJBExecutionEngine(EngineConfig config) : config_(config) {
        config_.validate();

        for (auto& snapshot : snapshots_) {
            const bool initialized = detail::build_snapshot_from_coefficients<Method>(
                config_, config_.eta_max, 0.0, 0, 0, snapshot);
            if (!initialized) {
                throw std::invalid_argument(
                    "configuration produces an unstable initial Riccati grid");
            }
        }
    }

    HJBExecutionEngine(const HJBExecutionEngine&) = delete;
    HJBExecutionEngine& operator=(const HJBExecutionEngine&) = delete;
    HJBExecutionEngine(HJBExecutionEngine&&) = delete;
    HJBExecutionEngine& operator=(HJBExecutionEngine&&) = delete;

    [[nodiscard]] UpdateResult try_update_friction(const KineticState& state) noexcept {
        if (config_.max_state_age_ns != 0U) {
            return record_update_result(UpdateResult::clock_required);
        }
        return record_update_result(try_update_validated(state));
    }

    [[nodiscard]] UpdateResult try_update_friction(const KineticState& state,
                                                   std::uint64_t now_ns) noexcept {
        if (!detail::is_valid_state(state)) {
            return record_update_result(UpdateResult::invalid_state);
        }
        if (state.timestamp_ns > now_ns) {
            return record_update_result(UpdateResult::future_timestamp);
        }
        if (config_.max_state_age_ns != 0U &&
            now_ns - state.timestamp_ns > config_.max_state_age_ns) {
            return record_update_result(UpdateResult::expired_state);
        }
        return record_update_result(try_update_validated(state));
    }

    void update_friction(const KineticState& state) noexcept {
        static_cast<void>(try_update_friction(state));
    }

    void update_friction(const KineticState& state, std::uint64_t now_ns) noexcept {
        static_cast<void>(try_update_friction(state, now_ns));
    }

    [[nodiscard]] double get_optimal_rate(double current_inventory,
                                          double current_time) const noexcept {
        if (!detail::is_finite(current_inventory) || !detail::is_finite(current_time)) {
            return 0.0;
        }

        const Snapshot& snapshot = acquire_latest_snapshot();
        const double a =
            detail::interpolate_a(snapshot, current_time, config_.time_horizon_seconds);
        const double rate = a * current_inventory * snapshot.inverse_two_eta;
        return detail::is_finite(rate) ? rate : 0.0;
    }

    [[nodiscard]] RateEvaluation evaluate_optimal_rate(double current_inventory,
                                                       double current_time) const noexcept {
        const Snapshot& snapshot = acquire_latest_snapshot();
        const SnapshotMetadata metadata = metadata_from(snapshot);
        if (!detail::is_finite(current_inventory) || !detail::is_finite(current_time)) {
            return RateEvaluation{
                .optimal_rate = 0.0,
                .riccati_coefficient = 0.0,
                .metadata = metadata,
                .status = RateEvaluationStatus::invalid_query,
            };
        }

        const double a =
            detail::interpolate_a(snapshot, current_time, config_.time_horizon_seconds);
        const double rate = a * current_inventory * snapshot.inverse_two_eta;
        if (!detail::is_finite(rate)) {
            return RateEvaluation{
                .optimal_rate = 0.0,
                .riccati_coefficient = a,
                .metadata = metadata,
                .status = RateEvaluationStatus::non_finite_rate,
            };
        }
        return RateEvaluation{
            .optimal_rate = rate,
            .riccati_coefficient = a,
            .metadata = metadata,
            .status = RateEvaluationStatus::valid,
        };
    }

    [[nodiscard]] SnapshotMetadata current_metadata() const noexcept {
        const Snapshot& snapshot = acquire_latest_snapshot();
        return metadata_from(snapshot);
    }

    [[nodiscard]] const EngineConfig& config() const noexcept { return config_; }

    [[nodiscard]] UpdateCountersSnapshot update_counters() const noexcept {
        return counters_.snapshot();
    }

  private:
    [[nodiscard]] UpdateResult record_update_result(UpdateResult result) noexcept {
        counters_.record(result);
        return result;
    }

    [[nodiscard]] static SnapshotMetadata metadata_from(const Snapshot& snapshot) noexcept {
        return SnapshotMetadata{
            .eta_kin = snapshot.eta_kin,
            .macro_volatility = snapshot.macro_volatility,
            .timestamp_ns = snapshot.timestamp_ns,
            .generation = snapshot.generation,
        };
    }

    [[nodiscard]] UpdateResult try_update_validated(const KineticState& state) noexcept {
        if (!detail::is_valid_state(state)) {
            return UpdateResult::invalid_state;
        }
        if (producer_.has_timestamp) {
            const bool timestamp_decreased = state.timestamp_ns < producer_.last_timestamp_ns;
            const bool timestamp_equal = state.timestamp_ns == producer_.last_timestamp_ns;
            if (timestamp_decreased ||
                (timestamp_equal &&
                 config_.timestamp_policy == TimestampPolicy::strictly_increasing)) {
                return UpdateResult::stale_timestamp;
            }
        }

        Snapshot& target = snapshots_[producer_.back_index];
        if (!detail::build_snapshot<Method>(config_, state, producer_.next_generation, target)) {
            return UpdateResult::unstable_integration;
        }

        const std::uint8_t published = static_cast<std::uint8_t>(producer_.back_index | dirty_mask);
        const std::uint8_t previous = shared_.middle.exchange(published, std::memory_order_acq_rel);
        producer_.back_index = decode_index(previous);
        producer_.last_timestamp_ns = state.timestamp_ns;
        producer_.has_timestamp = true;
        ++producer_.next_generation;
        return UpdateResult::published;
    }
    [[nodiscard]] static constexpr std::uint8_t decode_index(std::uint8_t state) noexcept {
        return static_cast<std::uint8_t>(state & index_mask);
    }

    [[nodiscard]] const Snapshot& acquire_latest_snapshot() const noexcept {
        std::uint8_t observed = shared_.middle.load(std::memory_order_acquire);
        if ((observed & dirty_mask) != 0U) {
            const std::uint8_t released_front = consumer_.front_index;
            if (shared_.middle.compare_exchange_strong(observed, released_front,
                                                       std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                consumer_.front_index = decode_index(observed);
            }
        }
        return snapshots_[consumer_.front_index];
    }

    const EngineConfig config_;
    alignas(cache_line_size) std::array<Snapshot, 3> snapshots_{};
    ProducerState producer_{};
    SharedState shared_{};
    mutable ConsumerState consumer_{};
    [[no_unique_address]] CounterStorage counters_{};
};

} // namespace kinetic_hjb
