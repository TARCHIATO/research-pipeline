#pragma once

#include <optional>
#include <type_traits>

#include "lob/domain/MarketTypes.h"

namespace lob::domain {

// Sequence continuity is scoped by this complete identity. TradingDay is
// included because daily venue identifiers and session state must not leak
// across business-day boundaries.
struct SourceIdentity final {
    FeedId feed_id;
    ChannelId channel_id;
    SessionId session_id;
    TradingDay trading_day;

    [[nodiscard]] friend constexpr bool operator==(
        const SourceIdentity&,
        const SourceIdentity&) noexcept = default;
};

// Exchange, capture, and local receive times belong to different clock
// domains. Capture and receive time are optional because offline sources may
// legitimately provide one without the other.
struct SourceContext final {
    SourceIdentity source;
    FeedSequence feed_sequence;
    ExchangeTimestamp exchange_timestamp;
    std::optional<CaptureTimestamp> capture_timestamp;
    std::optional<ReceiveTimestamp> receive_timestamp;
    std::optional<VenueInstrumentId> venue_instrument_id = std::nullopt;
    std::optional<VenueTrackingNumber> tracking_number = std::nullopt;

    [[nodiscard]] friend constexpr bool operator==(
        const SourceContext&,
        const SourceContext&) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<SourceIdentity>);
static_assert(std::is_trivially_copyable_v<SourceContext>);

}  // namespace lob::domain
