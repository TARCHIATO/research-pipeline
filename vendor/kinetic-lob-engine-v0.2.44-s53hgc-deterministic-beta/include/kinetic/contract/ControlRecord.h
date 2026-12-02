#pragma once

#include <cstddef>
#include <cstdint>

namespace kinetic::contract {

enum class ControlType : std::uint16_t {
    Invalid = 0,
    Gap = 1,
    Duplicate = 2,
    Reorder = 3,
    SessionReplacement = 4,
    Overflow = 5,
    Quality = 6,
    SnapshotReady = 7,
    Shutdown = 8,
};

struct alignas(64) ControlRecord final {
    ControlType type{ControlType::Invalid};
    std::uint16_t reserved{};
    std::uint32_t reason_code{};
    std::uint64_t session_id{};
    std::uint64_t first_sequence{};
    std::uint64_t last_sequence{};
    std::uint64_t observed_sequence{};
    std::uint64_t emitted_tsc{};
};

static_assert(sizeof(ControlRecord) == 64U);
static_assert(alignof(ControlRecord) == 64U);
static_assert(offsetof(ControlRecord, type) == 0U);
static_assert(offsetof(ControlRecord, session_id) == 8U);

}  // namespace kinetic::contract
