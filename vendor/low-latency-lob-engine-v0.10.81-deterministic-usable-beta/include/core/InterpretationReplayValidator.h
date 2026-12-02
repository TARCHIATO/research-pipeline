#ifndef CORE_INTERPRETATION_REPLAY_VALIDATOR_H
#define CORE_INTERPRETATION_REPLAY_VALIDATOR_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/InterpretationProtocol.h"

namespace core::interpretation {

enum class ReplayBatchError : std::uint8_t {
    None,
    Unavailable,
    CorrelationMismatch,
    AcknowledgementMismatch,
    InvalidStatus,
    MetadataMismatch,
    FrameCountMismatch,
    ByteLimitExceeded,
    MalformedFrame,
    NonEventFrame,
    SequenceMismatch,
    SourceIdentityMismatch,
};

struct ReplayBatchValidation final {
    bool valid = false;
    ReplayBatchError error = ReplayBatchError::None;
    ReplayUnavailableReason unavailable_reason = ReplayUnavailableReason::None;
    std::optional<lob::domain::SourceIdentity> source;
    std::uint64_t first_sequence = 0;
    std::uint64_t last_sequence = 0;
    std::size_t frame_count = 0;
    std::size_t total_bytes = 0;

    [[nodiscard]] explicit operator bool() const noexcept { return valid; }
};

// Validates a complete replay transaction without owning transport or book
// state. No range is accepted partially and no caller state is mutated.
class InterpretationReplayValidator final {
public:
    struct Config final {
        std::size_t maximum_frames = 1'000'000;
        std::size_t maximum_bytes = 64u * 1024u * 1024u;
    };

    InterpretationReplayValidator();
    explicit InterpretationReplayValidator(Config config);

    [[nodiscard]] ReplayBatchValidation validate(
        std::uint64_t request_id,
        std::uint64_t last_applied_sequence,
        const InterpretationControlResponse& response,
        std::span<const std::vector<std::uint8_t>> frames,
        std::optional<lob::domain::SourceIdentity> expected_source =
            std::nullopt) const noexcept;

private:
    Config config_;
};

}  // namespace core::interpretation

#endif
