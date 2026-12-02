#include "sim/Itch50Encoder.h"

#include <algorithm>
#include <limits>

#include "adapters/nasdaq/Itch50Schema.h"
#include "wire/BigEndianWriter.h"

namespace lob::sim::itch50 {
namespace {

constexpr std::uint64_t nanoseconds_per_day = 86'400'000'000'000ULL;
constexpr std::uint32_t maximum_price4 = 2'000'000'000U;

bool allowed(char value, std::string_view values) noexcept {
    return values.find(value) != std::string_view::npos;
}

bool printable(std::string_view value) noexcept {
    return std::all_of(value.begin(), value.end(), [](unsigned char character) {
        return character >= 0x20 && character <= 0x7e;
    });
}

bool put_text(Bytes& bytes, std::size_t offset, std::size_t width,
              std::string_view value, bool pad) {
    if (value.empty() || value.size() > width || !printable(value) ||
        (!pad && value.size() != width)) {
        return false;
    }
    std::fill_n(bytes.begin() + offset, width, static_cast<std::uint8_t>(' '));
    std::copy(value.begin(), value.end(), bytes.begin() + offset);
    return true;
}

EncodeResult message(char type, std::size_t size, const Header& header) {
    if (header.timestamp >= nanoseconds_per_day) {
        return {{}, EncodeError::InvalidField};
    }
    Bytes bytes(size);
    bytes[0] = static_cast<std::uint8_t>(type);
    (void)lob::wire::write_u16(bytes, 1, header.stock_locate);
    (void)lob::wire::write_u16(bytes, 3, header.tracking_number);
    (void)lob::wire::write_u48(bytes, 5, header.timestamp);
    return {std::move(bytes), EncodeError::None};
}

EncodeResult invalid() { return {{}, EncodeError::InvalidField}; }

}  // namespace

EncodeResult encode(const SystemEvent& input) {
    if (input.header.stock_locate != 0 ||
        !allowed(input.event_code, "OSQMEC")) {
        return invalid();
    }
    auto output = message('S', 12, input.header);
    if (output) output.bytes[11] = static_cast<std::uint8_t>(input.event_code);
    return output;
}

EncodeResult encode(const StockDirectory& input) {
    if (input.header.stock_locate == 0 || input.round_lot_size == 0 ||
        !allowed(input.market_category, "QGSNAPZV ") ||
        !allowed(input.financial_status, "DEQSGHJKCN ") ||
        !allowed(input.round_lots_only, "YN") ||
        !allowed(input.issue_classification, "ABCFILNOPQRSTU") ||
        !allowed(input.authenticity, "PT") ||
        !allowed(input.short_sale_threshold, "YN ") ||
        !allowed(input.ipo_flag, "YN ") ||
        !allowed(input.luld_tier, "12 ") ||
        !allowed(input.etp_flag, "YN ") ||
        !allowed(input.inverse_indicator, "YN")) {
        return invalid();
    }
    auto output = message('R', 39, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true) ||
        !put_text(output.bytes, 27, 2, input.issue_subtype, false)) {
        return invalid();
    }
    output.bytes[19] = input.market_category;
    output.bytes[20] = input.financial_status;
    (void)lob::wire::write_u32(output.bytes, 21, input.round_lot_size);
    output.bytes[25] = input.round_lots_only;
    output.bytes[26] = input.issue_classification;
    output.bytes[29] = input.authenticity;
    output.bytes[30] = input.short_sale_threshold;
    output.bytes[31] = input.ipo_flag;
    output.bytes[32] = input.luld_tier;
    output.bytes[33] = input.etp_flag;
    (void)lob::wire::write_u32(output.bytes, 34, input.etp_leverage_factor);
    output.bytes[38] = input.inverse_indicator;
    return output;
}

EncodeResult encode(const TradingAction& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.trading_state, "HPQT")) {
        return invalid();
    }
    auto output = message('H', 25, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true) ||
        !put_text(output.bytes, 21, 4, input.reason, false)) {
        return invalid();
    }
    output.bytes[19] = input.trading_state;
    output.bytes[20] = ' ';
    return output;
}

EncodeResult encode(const RegShoRestriction& input) {
    if (input.header.stock_locate == 0 || !allowed(input.action, "012")) {
        return invalid();
    }
    auto output = message('Y', 20, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    output.bytes[19] = input.action;
    return output;
}

EncodeResult encode(const MarketParticipantPosition& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.primary_market_maker, "YN") ||
        !allowed(input.market_maker_mode, "NPSRL") ||
        !allowed(input.participant_state, "AEWSD")) {
        return invalid();
    }
    auto output = message('L', 26, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 4, input.participant, false) ||
        !put_text(output.bytes, 15, 8, input.stock, true)) {
        return invalid();
    }
    output.bytes[23] = input.primary_market_maker;
    output.bytes[24] = input.market_maker_mode;
    output.bytes[25] = input.participant_state;
    return output;
}

EncodeResult encode(const MwcbDeclineLevels& input) {
    constexpr auto maximum_price = static_cast<std::uint64_t>(
        std::numeric_limits<std::int64_t>::max());
    if (input.header.stock_locate != 0 || input.level_one > maximum_price ||
        input.level_two > maximum_price || input.level_three > maximum_price) {
        return invalid();
    }
    auto output = message('V', 35, input.header);
    if (!output) return output;
    (void)lob::wire::write_u64(output.bytes, 11, input.level_one);
    (void)lob::wire::write_u64(output.bytes, 19, input.level_two);
    (void)lob::wire::write_u64(output.bytes, 27, input.level_three);
    return output;
}

EncodeResult encode(const MwcbStatus& input) {
    if (input.header.stock_locate != 0 ||
        !allowed(input.breached_level, "123")) {
        return invalid();
    }
    auto output = message('W', 12, input.header);
    if (output) output.bytes[11] = input.breached_level;
    return output;
}

EncodeResult encode(const IpoQuotingPeriod& input) {
    const bool anticipated = input.qualifier == 'A';
    const bool canceled = input.qualifier == 'C';
    if (input.header.stock_locate != 0 || (!anticipated && !canceled) ||
        input.release_seconds >= 86'400 || input.ipo_price > maximum_price4 ||
        (anticipated && (input.release_seconds == 0 || input.ipo_price == 0)) ||
        (canceled && (input.release_seconds != 0 || input.ipo_price != 0))) {
        return invalid();
    }
    auto output = message('K', 28, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u32(output.bytes, 19, input.release_seconds);
    output.bytes[23] = input.qualifier;
    (void)lob::wire::write_u32(output.bytes, 24, input.ipo_price);
    return output;
}

EncodeResult encode(const LuldAuctionCollar& input) {
    if (input.header.stock_locate == 0 ||
        input.reference_price > maximum_price4 ||
        input.upper_price > maximum_price4 ||
        input.lower_price > maximum_price4) {
        return invalid();
    }
    auto output = message('J', 35, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u32(output.bytes, 19, input.reference_price);
    (void)lob::wire::write_u32(output.bytes, 23, input.upper_price);
    (void)lob::wire::write_u32(output.bytes, 27, input.lower_price);
    (void)lob::wire::write_u32(output.bytes, 31, input.extension_number);
    return output;
}

EncodeResult encode(const OperationalHalt& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.market_code, "QBX") || !allowed(input.action, "HT")) {
        return invalid();
    }
    auto output = message('h', 21, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    output.bytes[19] = input.market_code;
    output.bytes[20] = input.action;
    return output;
}

EncodeResult encode(const DirectListingPriceDiscovery& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.open_eligible, "NY") ||
        input.minimum_allowable_price > maximum_price4 ||
        input.maximum_allowable_price > maximum_price4 ||
        input.near_execution_price > maximum_price4 ||
        input.near_execution_time >= nanoseconds_per_day ||
        input.lower_price_range_collar > maximum_price4 ||
        input.upper_price_range_collar > maximum_price4) {
        return invalid();
    }
    auto output = message('O', 48, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    output.bytes[19] = input.open_eligible;
    (void)lob::wire::write_u32(output.bytes, 20,
                               input.minimum_allowable_price);
    (void)lob::wire::write_u32(output.bytes, 24,
                               input.maximum_allowable_price);
    (void)lob::wire::write_u32(output.bytes, 28, input.near_execution_price);
    (void)lob::wire::write_u64(output.bytes, 32, input.near_execution_time);
    (void)lob::wire::write_u32(output.bytes, 40,
                               input.lower_price_range_collar);
    (void)lob::wire::write_u32(output.bytes, 44,
                               input.upper_price_range_collar);
    return output;
}

EncodeResult encode(const AddOrder& input) {
    if (input.header.stock_locate == 0 || input.order_reference == 0 ||
        input.shares == 0 || !allowed(input.side, "BS") ||
        input.price > maximum_price4) {
        return invalid();
    }
    auto output = message('A', 36, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 24, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u64(output.bytes, 11, input.order_reference);
    output.bytes[19] = input.side;
    (void)lob::wire::write_u32(output.bytes, 20, input.shares);
    (void)lob::wire::write_u32(output.bytes, 32, input.price);
    return output;
}

EncodeResult encode(const AddOrderWithAttribution& input) {
    const auto& order = input.order;
    if (order.header.stock_locate == 0 || order.order_reference == 0 ||
        order.shares == 0 || !allowed(order.side, "BS") ||
        order.price > maximum_price4) {
        return invalid();
    }
    auto output = message('F', 40, order.header);
    if (!output) return output;
    if (!put_text(output.bytes, 24, 8, order.stock, true) ||
        !put_text(output.bytes, 36, 4, input.attribution, false)) {
        return invalid();
    }
    (void)lob::wire::write_u64(output.bytes, 11, order.order_reference);
    output.bytes[19] = order.side;
    (void)lob::wire::write_u32(output.bytes, 20, order.shares);
    (void)lob::wire::write_u32(output.bytes, 32, order.price);
    return output;
}

EncodeResult encode(const OrderExecuted& input) {
    if (input.header.stock_locate == 0 || input.order_reference == 0 ||
        input.executed_shares == 0 || input.match_number == 0) {
        return invalid();
    }
    auto output = message('E', 31, input.header);
    if (!output) return output;
    (void)lob::wire::write_u64(output.bytes, 11, input.order_reference);
    (void)lob::wire::write_u32(output.bytes, 19, input.executed_shares);
    (void)lob::wire::write_u64(output.bytes, 23, input.match_number);
    return output;
}

EncodeResult encode(const OrderExecutedWithPrice& input) {
    const auto& execution = input.execution;
    if (execution.header.stock_locate == 0 ||
        execution.order_reference == 0 || execution.executed_shares == 0 ||
        execution.match_number == 0 || !allowed(input.printable, "YN") ||
        input.execution_price > maximum_price4) {
        return invalid();
    }
    auto output = message('C', 36, execution.header);
    if (!output) return output;
    (void)lob::wire::write_u64(output.bytes, 11, execution.order_reference);
    (void)lob::wire::write_u32(output.bytes, 19, execution.executed_shares);
    (void)lob::wire::write_u64(output.bytes, 23, execution.match_number);
    output.bytes[31] = input.printable;
    (void)lob::wire::write_u32(output.bytes, 32, input.execution_price);
    return output;
}

EncodeResult encode(const OrderCancel& input) {
    if (input.header.stock_locate == 0 || input.order_reference == 0 ||
        input.canceled_shares == 0) {
        return invalid();
    }
    auto output = message('X', 23, input.header);
    if (!output) return output;
    (void)lob::wire::write_u64(output.bytes, 11, input.order_reference);
    (void)lob::wire::write_u32(output.bytes, 19, input.canceled_shares);
    return output;
}

EncodeResult encode(const OrderDelete& input) {
    if (input.header.stock_locate == 0 || input.order_reference == 0) {
        return invalid();
    }
    auto output = message('D', 19, input.header);
    if (output) {
        (void)lob::wire::write_u64(output.bytes, 11, input.order_reference);
    }
    return output;
}

EncodeResult encode(const OrderReplace& input) {
    if (input.header.stock_locate == 0 ||
        input.original_order_reference == 0 || input.new_order_reference == 0 ||
        input.original_order_reference == input.new_order_reference ||
        input.shares == 0 || input.price > maximum_price4) {
        return invalid();
    }
    auto output = message('U', 35, input.header);
    if (!output) return output;
    (void)lob::wire::write_u64(output.bytes, 11,
                               input.original_order_reference);
    (void)lob::wire::write_u64(output.bytes, 19, input.new_order_reference);
    (void)lob::wire::write_u32(output.bytes, 27, input.shares);
    (void)lob::wire::write_u32(output.bytes, 31, input.price);
    return output;
}

EncodeResult encode(const NonCrossTrade& input) {
    if (input.header.stock_locate == 0 || !allowed(input.side, "BS") ||
        input.shares == 0 || input.price > maximum_price4 ||
        input.match_number == 0) return invalid();
    auto output = message('P', 44, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 24, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u64(output.bytes, 11, 0);
    output.bytes[19] = input.side;
    (void)lob::wire::write_u32(output.bytes, 20, input.shares);
    (void)lob::wire::write_u32(output.bytes, 32, input.price);
    (void)lob::wire::write_u64(output.bytes, 36, input.match_number);
    return output;
}

EncodeResult encode(const CrossTrade& input) {
    if (input.header.stock_locate == 0 || input.cross_price > maximum_price4 ||
        input.match_number == 0 || !allowed(input.cross_type, "OCH")) {
        return invalid();
    }
    auto output = message('Q', 40, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 19, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u64(output.bytes, 11, input.shares);
    (void)lob::wire::write_u32(output.bytes, 27, input.cross_price);
    (void)lob::wire::write_u64(output.bytes, 31, input.match_number);
    output.bytes[39] = input.cross_type;
    return output;
}

EncodeResult encode(const BrokenTrade& input) {
    if (input.header.stock_locate == 0 || input.match_number == 0) return invalid();
    auto output = message('B', 19, input.header);
    if (output) (void)lob::wire::write_u64(output.bytes, 11, input.match_number);
    return output;
}

EncodeResult encode(const NetOrderImbalance& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.imbalance_direction, "BSNOP") ||
        input.far_price > maximum_price4 || input.near_price > maximum_price4 ||
        input.current_reference_price > maximum_price4 ||
        !allowed(input.cross_type, "OCHA") ||
        !allowed(input.price_variation_indicator, "L123456789ABC ")) {
        return invalid();
    }
    auto output = message('I', 50, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 28, 8, input.stock, true)) return invalid();
    (void)lob::wire::write_u64(output.bytes, 11, input.paired_shares);
    (void)lob::wire::write_u64(output.bytes, 19, input.imbalance_shares);
    output.bytes[27] = input.imbalance_direction;
    (void)lob::wire::write_u32(output.bytes, 36, input.far_price);
    (void)lob::wire::write_u32(output.bytes, 40, input.near_price);
    (void)lob::wire::write_u32(output.bytes, 44,
                               input.current_reference_price);
    output.bytes[48] = input.cross_type;
    output.bytes[49] = input.price_variation_indicator;
    return output;
}

EncodeResult encode(const RetailInterest& input) {
    if (input.header.stock_locate == 0 ||
        !allowed(input.interest_flag, "NBSA")) return invalid();
    auto output = message('N', 20, input.header);
    if (!output) return output;
    if (!put_text(output.bytes, 11, 8, input.stock, true)) return invalid();
    output.bytes[19] = input.interest_flag;
    return output;
}

}  // namespace lob::sim::itch50
