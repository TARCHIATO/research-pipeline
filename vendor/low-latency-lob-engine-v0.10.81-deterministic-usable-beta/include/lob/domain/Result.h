#pragma once

#include <cstdint>
#include <optional>
#include <type_traits>
#include <variant>

#include "lob/domain/NormalizedEvent.h"

namespace lob::domain {

enum class ErrorClass : std::uint8_t {
    ExpectedCondition = 0,
    RecoverableAnomaly = 1,
    RejectedStatePreserved = 2,
    StateThreatening = 3,
    ProcessOrDurabilityFailure = 4,
};

enum class ErrorScope : std::uint8_t {
    Message,
    Instrument,
    Session,
    Feed,
    Consumer,
    Process,
};

enum class ErrorCode : std::uint16_t {
    None = 0,
    IgnoredInput,
    UnsupportedMessageType,
    MalformedFrame,
    InvalidMessageLength,
    InvalidFieldValue,
    UnknownInstrument,
    DuplicateOrder,
    UnknownOrder,
    InvalidQuantityTransition,
    ReplacementCollision,
    DuplicateMatch,
    UnknownMatch,
    DuplicateBrokenTrade,
    StaleSequence,
    ForwardSequenceGap,
    RecoveryFailed,
    SessionIdentityChanged,
    SessionClosed,
    CapacityExhausted,
    PublicationCompromised,
    PersistenceFailure,
    InvariantViolation,
};

struct ProcessingError final {
    SourceContext context;
    ErrorCode code;
    ErrorClass classification;
    ErrorScope scope;
    std::optional<FeedSequence> expected_sequence;
    std::optional<InstrumentId> instrument_id;
    std::optional<OrderId> order_id;
    StateValidity validity_before;
    StateValidity validity_after;
};

using DecodeOutcome = std::variant<NormalizedEvent, ProcessingError>;

enum class TransitionStatus : std::uint8_t {
    Applied,
    Ignored,
    Rejected,
    RecoveryRequired,
    Quarantined,
    CapacityExhausted,
};

class TransitionResult final {
public:
    [[nodiscard]] static constexpr TransitionResult applied(
        StateValidity validity) noexcept {
        return {TransitionStatus::Applied, ErrorCode::None, validity, validity};
    }

    [[nodiscard]] static constexpr TransitionResult ignored(
        StateValidity validity,
        ErrorCode reason = ErrorCode::IgnoredInput) noexcept {
        return {TransitionStatus::Ignored, reason, validity, validity};
    }

    [[nodiscard]] static constexpr TransitionResult rejected(
        StateValidity validity,
        ErrorCode reason) noexcept {
        return {TransitionStatus::Rejected, reason, validity, validity};
    }

    [[nodiscard]] static constexpr TransitionResult recovery_required(
        StateValidity before,
        ErrorCode reason = ErrorCode::ForwardSequenceGap) noexcept {
        return {TransitionStatus::RecoveryRequired, reason, before,
                StateValidity::Recovering};
    }

    [[nodiscard]] static constexpr TransitionResult recovery_completed(
        StateValidity before) noexcept {
        return {TransitionStatus::Applied, ErrorCode::None, before,
                StateValidity::Valid};
    }

    [[nodiscard]] static constexpr TransitionResult quarantined(
        StateValidity before,
        ErrorCode reason) noexcept {
        return {TransitionStatus::Quarantined, reason, before,
                StateValidity::Quarantined};
    }

    [[nodiscard]] static constexpr TransitionResult capacity_exhausted(
        StateValidity before) noexcept {
        return {TransitionStatus::CapacityExhausted, ErrorCode::CapacityExhausted,
                before, StateValidity::Quarantined};
    }

    [[nodiscard]] constexpr TransitionStatus status() const noexcept { return status_; }
    [[nodiscard]] constexpr ErrorCode error() const noexcept { return error_; }
    [[nodiscard]] constexpr StateValidity validity_before() const noexcept { return before_; }
    [[nodiscard]] constexpr StateValidity validity_after() const noexcept { return after_; }
    [[nodiscard]] constexpr bool state_mutated() const noexcept {
        return status_ == TransitionStatus::Applied;
    }
    [[nodiscard]] constexpr bool official_publication_allowed() const noexcept {
        return state_mutated() && after_ == StateValidity::Valid;
    }

private:
    constexpr TransitionResult(TransitionStatus status, ErrorCode error,
                               StateValidity before, StateValidity after) noexcept
        : status_(status), error_(error), before_(before), after_(after) {}

    TransitionStatus status_;
    ErrorCode error_;
    StateValidity before_;
    StateValidity after_;
};

static_assert(std::is_trivially_copyable_v<ProcessingError>);
static_assert(std::is_trivially_copyable_v<DecodeOutcome>);
static_assert(std::is_trivially_copyable_v<TransitionResult>);

}  // namespace lob::domain
