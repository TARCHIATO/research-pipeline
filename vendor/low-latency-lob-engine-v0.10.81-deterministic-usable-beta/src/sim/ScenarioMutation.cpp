#include "sim/ScenarioMutation.h"

namespace lob::sim {

MutationResult apply_mutations(
    Bytes& bytes,
    std::span<const ScenarioMutation> mutations,
    MutationLayer layer) noexcept {
    for (std::size_t index = 0; index < mutations.size(); ++index) {
        const auto& mutation = mutations[index];
        if (mutation.layer != layer) continue;
        if (mutation.kind == MutationKind::Truncate) {
            if (mutation.offset_or_count == 0 ||
                mutation.offset_or_count > bytes.size()) {
                return {MutationError::InvalidCount, index};
            }
            bytes.resize(bytes.size() - mutation.offset_or_count);
        } else {
            if (mutation.offset_or_count >= bytes.size()) {
                return {MutationError::OffsetOutOfRange, index};
            }
            bytes[mutation.offset_or_count] = mutation.value;
        }
    }
    return {};
}

bool has_mutations(std::span<const ScenarioMutation> mutations,
                   MutationLayer layer) noexcept {
    for (const auto& mutation : mutations) {
        if (mutation.layer == layer) return true;
    }
    return false;
}

}  // namespace lob::sim
