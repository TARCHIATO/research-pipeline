#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "sim/PacketEncoder.h"

namespace lob::sim {

enum class MutationLayer : std::uint8_t {
    MoldUdp64,
    Ethernet,
};

enum class MutationKind : std::uint8_t {
    Truncate,
    SetByte,
};

struct ScenarioMutation final {
    MutationLayer layer = MutationLayer::MoldUdp64;
    MutationKind kind = MutationKind::Truncate;
    std::uint32_t offset_or_count = 0;
    std::uint8_t value = 0;
};

enum class MutationError : std::uint8_t {
    None,
    InvalidCount,
    OffsetOutOfRange,
};

struct MutationResult final {
    MutationError error = MutationError::None;
    std::size_t mutation_index = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == MutationError::None;
    }
};

// Applies mutations in declaration order. Truncation removes bytes from the
// tail; set-byte offsets are zero-based within the selected protocol layer.
[[nodiscard]] MutationResult apply_mutations(
    Bytes& bytes,
    std::span<const ScenarioMutation> mutations,
    MutationLayer layer) noexcept;

[[nodiscard]] bool has_mutations(
    std::span<const ScenarioMutation> mutations,
    MutationLayer layer) noexcept;

}  // namespace lob::sim
