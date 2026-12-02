#pragma once

#include "kinetic/pipeline/KineticPipeline.h"
#include "kinetic/replay/ReferenceOrderBook.h"
#include "kinetic/replay/StateVector.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::replay {

struct ReplaySummary final {
    std::size_t records{};
    std::size_t applied{};
    std::size_t duplicate{};
    std::size_t rejected{};
    std::size_t oracle_mismatches{};
    std::uint64_t first_sequence{};
    std::uint64_t last_sequence{};
    std::uint64_t digest{1469598103934665603ULL};

    [[nodiscard]] bool ok() const noexcept {
        return oracle_mismatches == 0U;
    }
};

// Single-threaded deterministic replay adapter. It is deliberately kept out
// of the live data-plane: no allocations, I/O, clock reads or synchronization.
template <std::size_t OrderCapacity>
class ReplayHarness final {
public:
    explicit ReplayHarness(pde::PdeParameters parameters) noexcept
        : pipeline_(parameters) {}

    [[nodiscard]] pipeline::ProcessResult process(
        const std::uint64_t session_id,
        const contract::CanonicalRecord& record) noexcept {
        const pipeline::ProcessResult result =
            pipeline_.processEvent(session_id, record);
        observe(record, result);
        if (result.status == pipeline::ProcessStatus::Applied) {
            const ReferenceApplyResult reference = oracle_.apply(record);
            if (reference.status != ReferenceApplyStatus::Applied ||
                reference.quantity_after !=
                    pipeline_.shadow().quantity(record.order_id) ||
                reference.quantity_before != result.quantity_before) {
                ++summary_.oracle_mismatches;
            }
        }
        return result;
    }

    [[nodiscard]] ReplaySummary replay(
        const std::uint64_t session_id,
        const std::span<const contract::CanonicalRecord> records) noexcept {
        for (const contract::CanonicalRecord& record : records) {
            (void)process(session_id, record);
        }
        return summary_;
    }

    void seedAfterSnapshot(const std::uint64_t session_id,
                           const std::uint64_t snapshot_sequence) noexcept {
        pipeline_.seedAfterSnapshot(session_id, snapshot_sequence);
    }

    [[nodiscard]] bool restoreFromSnapshot(
        const snapshot::SnapshotData& snapshot,
        const std::span<const contract::CanonicalRecord> add_records) noexcept {
        ReferenceOrderBook<OrderCapacity> next_oracle{};
        for (const contract::CanonicalRecord& record : add_records) {
            const ReferenceApplyResult applied = next_oracle.apply(record);
            if (applied.status != ReferenceApplyStatus::Applied) {
                return false;
            }
        }
        if (!pipeline_.restoreFromSnapshot(snapshot, add_records)) {
            return false;
        }
        oracle_ = next_oracle;
        summary_ = ReplaySummary{};
        return true;
    }

    [[nodiscard]] const pipeline::KineticPipeline<OrderCapacity>& pipeline()
        const noexcept {
        return pipeline_;
    }

    [[nodiscard]] ReplaySummary summary() const noexcept { return summary_; }

    [[nodiscard]] StateVector<OrderCapacity> stateVector() const noexcept {
        return makeStateVector(pipeline_);
    }

private:
    static constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

    static void mix(std::uint64_t& digest, const std::uint64_t value) noexcept {
        std::uint64_t bits = value;
        for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
            digest ^= bits & 0xFFU;
            digest *= kFnvPrime;
            bits >>= 8U;
        }
    }

    void observe(const contract::CanonicalRecord& record,
                 const pipeline::ProcessResult result) noexcept {
        if (summary_.records == 0U) {
            summary_.first_sequence = record.kinetic_sequence;
        }
        summary_.last_sequence = record.kinetic_sequence;
        ++summary_.records;
        switch (result.status) {
            case pipeline::ProcessStatus::Applied:
                ++summary_.applied;
                break;
            case pipeline::ProcessStatus::Duplicate:
                ++summary_.duplicate;
                break;
            default:
                ++summary_.rejected;
                break;
        }
        mix(summary_.digest, record.kinetic_sequence);
        mix(summary_.digest, static_cast<std::uint64_t>(result.status));
        mix(summary_.digest, result.quantity_before);
        mix(summary_.digest, result.quantity_after);
    }

    pipeline::KineticPipeline<OrderCapacity> pipeline_;
    ReferenceOrderBook<OrderCapacity> oracle_{};
    ReplaySummary summary_{};
};

}  // namespace kinetic::replay
