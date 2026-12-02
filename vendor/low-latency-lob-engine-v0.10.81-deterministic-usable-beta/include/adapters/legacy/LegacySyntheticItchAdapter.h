#pragma once

#include <cstdint>
#include <optional>

#include "lob/domain/Result.h"
#include "protocol/ItchMessages.h"

namespace protocol { class StockDirectory; }

namespace lob::adapters::legacy {

// Decoder for the repository's pre-Phase-2 synthetic format. This is
// intentionally not called Nasdaq ITCH: its locate and timestamp widths do
// not match TotalView-ITCH 5.0.
class LegacySyntheticItchAdapter final {
public:
    explicit LegacySyntheticItchAdapter(protocol::StockDirectory& directory)
        : directory_(&directory) {}

    // Control-plane operation used only when a verified complete channel
    // rebuild replaces every channel-scoped state object.
    void rebind_directory(protocol::StockDirectory& directory) noexcept {
        directory_ = &directory;
    }

    [[nodiscard]] domain::DecodeOutcome decode_message(
        const uint8_t* data, uint32_t length, domain::SourceContext context);

    [[nodiscard]] domain::DecodeOutcome decode_packet(
        const uint8_t* payload, uint32_t length, domain::SourceContext context);

private:
    domain::DecodeOutcome decode_stock_directory(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_trading_action(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_add_order(const uint8_t*, domain::SourceContext, bool);
    domain::DecodeOutcome decode_order_executed(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_order_cancel(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_order_delete(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_order_replace(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_trade(const uint8_t*, domain::SourceContext);
    domain::DecodeOutcome decode_cross_trade(const uint8_t*, domain::SourceContext);
    domain::ProcessingError error(
        domain::SourceContext, domain::ErrorCode, domain::ErrorClass,
        std::optional<domain::InstrumentId> = std::nullopt,
        std::optional<domain::OrderId> = std::nullopt) const;

    static constexpr uint32_t NETWORK_HEADER_SIZE = 42;
    protocol::StockDirectory* directory_;
};

}  // namespace lob::adapters::legacy
