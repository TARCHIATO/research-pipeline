#pragma once

#include <optional>

#include "core/PortableBinary.h"
#include "lob/domain/NormalizedEvent.h"

namespace core::journal {

// Values 1-11 intentionally reuse PersistedEventKind so snapshot-retained
// events have one canonical payload encoding in both persistence artifacts.
enum class JournalEventKind : std::uint8_t {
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
    Session = 12,
    AddOrder = 13,
    ExecuteOrder = 14,
    CancelOrder = 15,
    DeleteOrder = 16,
    ReplaceOrder = 17,
    Trade = 18,
    CrossTrade = 19,
    BrokenTrade = 20,
    AdapterExtension = 21,
};

struct EventDecodeResult final {
    std::optional<lob::domain::NormalizedEvent> event;
    portable::DecodeError error = portable::DecodeError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return event.has_value();
    }
};

class JournalEventCodec final {
public:
    // Encodes one complete normalized event without outer record or batch
    // framing. Every event kind in the public normalized vocabulary is covered.
    static bool encode(const lob::domain::NormalizedEvent& event,
                       portable::BinaryWriter& writer);

    [[nodiscard]] static EventDecodeResult decode(
        portable::BinaryReader& reader) noexcept;
};

}  // namespace core::journal
