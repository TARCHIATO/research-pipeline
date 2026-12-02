#pragma once

#include <optional>

#include "core/PortableBinary.h"
#include "lob/domain/NormalizedEvent.h"

namespace core::snapshot {

enum class PersistedEventKind : std::uint8_t {
    InstrumentDirectory = 1,
    TradingStatus = 2,
    RegulatoryStatus = 3,
    Imbalance = 4,
    ReferencePrice = 5,
    MarketParticipantPosition = 6,
    CircuitBreakerThreshold = 7,
    IpoQuotingPeriod = 8,
    AuctionCollar = 9,
    OperationalHalt = 10,
    DirectListingPriceDiscovery = 11,
};

struct EventDecodeResult final {
    std::optional<lob::domain::NormalizedEvent> event;
    portable::DecodeError error = portable::DecodeError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return event.has_value();
    }
};

class SnapshotEventCodec final {
public:
    // Appends one event payload without record framing. Only authoritative
    // state retained by LobEngine is accepted; live mutation events fail.
    static bool encode(const lob::domain::NormalizedEvent& event,
                       portable::BinaryWriter& writer);

    [[nodiscard]] static EventDecodeResult decode(
        portable::BinaryReader& reader) noexcept;
};

}  // namespace core::snapshot
