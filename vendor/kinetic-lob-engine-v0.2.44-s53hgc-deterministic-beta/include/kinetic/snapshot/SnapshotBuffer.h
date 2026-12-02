#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace kinetic::snapshot {

inline constexpr std::size_t kGridCells = 256U;

enum class SlotState : std::uint8_t {
    Writing = 0,
    Ready = 1,
    Consumed = 2,
};

struct SnapshotData final {
    std::uint64_t session_id{};
    std::uint64_t snapshot_sequence{};
    std::uint64_t source_commit_sequence{};
    std::int32_t origin_tick{};
    std::uint32_t metadata_generation{};
    std::uint32_t lut_generation{};
    std::array<float, kGridCells> rho{};
};

struct SnapshotEnvelope final {
    SnapshotData data{};
    std::uint32_t payload_bytes{};
    std::uint32_t digest{};
};

static_assert(sizeof(SnapshotData) == 1064U);

[[nodiscard]] std::uint32_t checksum(const SnapshotData& data) noexcept;

class DoubleSnapshotBuffer final {
public:
    static_assert(std::atomic<std::uint8_t>::is_always_lock_free,
                  "snapshot state must be lock-free");

    DoubleSnapshotBuffer() noexcept;
    DoubleSnapshotBuffer(const DoubleSnapshotBuffer&) = delete;
    DoubleSnapshotBuffer& operator=(const DoubleSnapshotBuffer&) = delete;

    // Producer-only. The source payload is copied while the selected slot is
    // owned by the producer, then published with release semantics.
    [[nodiscard]] bool publish(const SnapshotData& data) noexcept;

    // Consumer-only. The payload is copied locally before the slot is released.
    [[nodiscard]] bool consume(SnapshotEnvelope& out) noexcept;

private:
    struct Slot final {
        alignas(64) std::atomic<SlotState> state{SlotState::Consumed};
        std::uint64_t generation{};
        SnapshotEnvelope envelope{};
    };

    std::array<Slot, 2U> slots_{};
    std::uint64_t next_generation_{1U};
    std::size_t producer_slot_{0U};
    std::size_t consumer_slot_{0U};
};

}  // namespace kinetic::snapshot
