#pragma once

#include <cstdint>
#include <optional>

#include "lob/domain/Result.h"

namespace protocol { class StockDirectory; }

namespace lob::adapters::nasdaq {

// Bounds-safe decoder for the pinned Nasdaq TotalView-ITCH 5.0 revision.
// It consumes exactly one MoldUDP64 length-delimited message and owns no
// transport or book-mutation behavior.
class NasdaqItch50Adapter final {
public:
    explicit NasdaqItch50Adapter(protocol::StockDirectory& directory)
        : directory_(&directory) {}

    // Control-plane operation used only when a verified complete channel
    // rebuild replaces every channel-scoped state object.
    void rebind_directory(protocol::StockDirectory& directory) noexcept {
        directory_ = &directory;
    }

    [[nodiscard]] domain::DecodeOutcome decode_message(
        const std::uint8_t* data,
        std::uint16_t length,
        domain::SourceContext context);

private:
    [[nodiscard]] domain::DecodeOutcome decode_system_event(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_stock_directory(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_trading_action(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_reg_sho(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_participant_position(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_mwcb_levels(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_mwcb_status(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_ipo_quoting_period(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_auction_collar(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_operational_halt(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_direct_listing(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_add_order(
        const std::uint8_t* data, domain::SourceContext context, bool attributed);
    [[nodiscard]] domain::DecodeOutcome decode_order_executed(
        const std::uint8_t* data, domain::SourceContext context, bool with_price);
    [[nodiscard]] domain::DecodeOutcome decode_order_cancel(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_order_delete(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_order_replace(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_trade(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_cross_trade(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_broken_trade(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_imbalance(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::DecodeOutcome decode_retail_interest(
        const std::uint8_t* data, domain::SourceContext context);
    [[nodiscard]] domain::ProcessingError error(
        domain::SourceContext context,
        domain::ErrorCode code,
        domain::ErrorClass classification,
        std::optional<domain::InstrumentId> instrument = std::nullopt,
        std::optional<domain::OrderId> order = std::nullopt) const;

    protocol::StockDirectory* directory_;
};

}  // namespace lob::adapters::nasdaq
