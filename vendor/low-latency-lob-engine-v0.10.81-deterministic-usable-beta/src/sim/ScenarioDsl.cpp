#include "sim/ScenarioDsl.h"

#include <charconv>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "sim/Itch50Encoder.h"

namespace lob::sim {
namespace {

using Fields = std::map<std::string, std::string, std::less<>>;
constexpr std::size_t maximum_scenario_packets = 1'000'000;

struct Line final {
    std::vector<std::string> tokens;
    DslError error = DslError::None;
};

Line tokenize(std::string_view input) {
    Line result;
    std::string token;
    bool quoted = false;
    for (const char character : input) {
        if (character == '"') {
            quoted = !quoted;
            continue;
        }
        if (character == '#' && !quoted) break;
        if ((character == ' ' || character == '\t' || character == '\r') &&
            !quoted) {
            if (!token.empty()) {
                result.tokens.push_back(std::move(token));
                token.clear();
            }
            continue;
        }
        token.push_back(character);
    }
    if (quoted) result.error = DslError::UnterminatedQuote;
    if (!token.empty()) result.tokens.push_back(std::move(token));
    return result;
}

std::optional<Fields> fields(const std::vector<std::string>& tokens,
                             std::size_t first, DslError& error) {
    Fields parsed;
    for (std::size_t index = first; index < tokens.size(); ++index) {
        const auto separator = tokens[index].find('=');
        if (separator == std::string::npos || separator == 0 ||
            separator + 1 == tokens[index].size()) {
            error = DslError::InvalidSyntax;
            return std::nullopt;
        }
        auto [position, inserted] = parsed.emplace(
            tokens[index].substr(0, separator), tokens[index].substr(separator + 1));
        (void)position;
        if (!inserted) {
            error = DslError::DuplicateField;
            return std::nullopt;
        }
    }
    return parsed;
}

std::optional<std::string> take(Fields& values, std::string_view key) {
    const auto found = values.find(key);
    if (found == values.end()) return std::nullopt;
    std::string result = std::move(found->second);
    values.erase(found);
    return result;
}

std::optional<std::string> text(Fields& values, std::string_view key,
                                DslError& error) {
    auto result = take(values, key);
    if (!result && error == DslError::None) error = DslError::MissingField;
    return result;
}

template <typename Integer>
std::optional<Integer> number(Fields& values, std::string_view key,
                              DslError& error) {
    const auto text = take(values, key);
    if (!text) {
        if (error == DslError::None) error = DslError::MissingField;
        return std::nullopt;
    }
    Integer value{};
    const auto parsed = std::from_chars(
        text->data(), text->data() + text->size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text->data() + text->size()) {
        if (error == DslError::None) error = DslError::InvalidValue;
        return std::nullopt;
    }
    return value;
}

std::optional<char> character(Fields& values, std::string_view key,
                              DslError& error) {
    const auto text = take(values, key);
    if (!text && error == DslError::None) error = DslError::MissingField;
    else if (text && text->size() != 1 && error == DslError::None) {
        error = DslError::InvalidValue;
    }
    return text && text->size() == 1 ? std::optional{(*text)[0]} : std::nullopt;
}

std::optional<itch50::Header> header(Fields& values, DslError& error) {
    const auto locate = number<std::uint16_t>(values, "locate", error);
    const auto tracking = number<std::uint16_t>(values, "tracking", error);
    const auto timestamp = number<std::uint64_t>(values, "timestamp", error);
    if (!locate || !tracking || !timestamp) return std::nullopt;
    return itch50::Header{*locate, *tracking, *timestamp};
}

EncodeResult encode_message(std::string_view type, Fields& values,
                            DslError& error) {
    const auto common = header(values, error);
    if (!common) {
        if (error == DslError::None) error = DslError::MissingField;
        return {};
    }
    EncodeResult encoded;
    if (type == "S") {
        const auto event = character(values, "event", error);
        if (event) encoded = itch50::encode(itch50::SystemEvent{*common, *event});
    } else if (type == "R") {
        const auto stock = text(values, "stock", error);
        const auto market = character(values, "market", error);
        const auto financial = character(values, "financial", error);
        const auto round_lot = number<std::uint32_t>(values, "round_lot", error);
        const auto round_only = character(values, "round_only", error);
        const auto issue_class = character(values, "issue_class", error);
        const auto issue_subtype = text(values, "issue_subtype", error);
        const auto authenticity = character(values, "authenticity", error);
        const auto threshold = character(values, "threshold", error);
        const auto ipo = character(values, "ipo", error);
        const auto tier = character(values, "tier", error);
        const auto etp = character(values, "etp", error);
        const auto leverage = number<std::uint32_t>(values, "leverage", error);
        const auto inverse = character(values, "inverse", error);
        if (stock && market && financial && round_lot && round_only &&
            issue_class && issue_subtype && authenticity && threshold && ipo &&
            tier && etp && leverage && inverse) {
            encoded = itch50::encode(itch50::StockDirectory{*common, *stock,
                *market, *financial, *round_lot, *round_only, *issue_class,
                *issue_subtype, *authenticity, *threshold, *ipo, *tier, *etp,
                *leverage, *inverse});
        }
    } else if (type == "H") {
        const auto stock = text(values, "stock", error);
        const auto state = character(values, "state", error);
        const auto reason = text(values, "reason", error);
        if (stock && state && reason) encoded = itch50::encode(
            itch50::TradingAction{*common, *stock, *state, *reason});
    } else if (type == "Y") {
        const auto stock = text(values, "stock", error);
        const auto action = character(values, "action", error);
        if (stock && action) encoded = itch50::encode(
            itch50::RegShoRestriction{*common, *stock, *action});
    } else if (type == "L") {
        const auto participant = text(values, "participant", error);
        const auto stock = text(values, "stock", error);
        const auto primary = character(values, "primary", error);
        const auto mode = character(values, "mode", error);
        const auto state = character(values, "state", error);
        if (participant && stock && primary && mode && state) {
            encoded = itch50::encode(itch50::MarketParticipantPosition{
                *common, *participant, *stock, *primary, *mode, *state});
        }
    } else if (type == "V") {
        const auto one = number<std::uint64_t>(values, "level1", error);
        const auto two = number<std::uint64_t>(values, "level2", error);
        const auto three = number<std::uint64_t>(values, "level3", error);
        if (one && two && three) encoded = itch50::encode(
            itch50::MwcbDeclineLevels{*common, *one, *two, *three});
    } else if (type == "W") {
        const auto level = character(values, "level", error);
        if (level) encoded = itch50::encode(itch50::MwcbStatus{*common, *level});
    } else if (type == "K") {
        const auto stock = text(values, "stock", error);
        const auto release = number<std::uint32_t>(values, "release", error);
        const auto qualifier = character(values, "qualifier", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        if (stock && release && qualifier && price) encoded = itch50::encode(
            itch50::IpoQuotingPeriod{
                *common, *stock, *release, *qualifier, *price});
    } else if (type == "J") {
        const auto stock = text(values, "stock", error);
        const auto reference = number<std::uint32_t>(values, "reference", error);
        const auto upper = number<std::uint32_t>(values, "upper", error);
        const auto lower = number<std::uint32_t>(values, "lower", error);
        const auto extension = number<std::uint32_t>(values, "extension", error);
        if (stock && reference && upper && lower && extension) {
            encoded = itch50::encode(itch50::LuldAuctionCollar{
                *common, *stock, *reference, *upper, *lower, *extension});
        }
    } else if (type == "h") {
        const auto stock = text(values, "stock", error);
        const auto market = character(values, "market", error);
        const auto action = character(values, "action", error);
        if (stock && market && action) encoded = itch50::encode(
            itch50::OperationalHalt{*common, *stock, *market, *action});
    } else if (type == "O") {
        const auto stock = text(values, "stock", error);
        const auto eligible = character(values, "eligible", error);
        const auto minimum = number<std::uint32_t>(values, "minimum", error);
        const auto maximum = number<std::uint32_t>(values, "maximum", error);
        const auto near_price = number<std::uint32_t>(values, "near_price", error);
        const auto near_time = number<std::uint64_t>(values, "near_time", error);
        const auto lower = number<std::uint32_t>(values, "lower", error);
        const auto upper = number<std::uint32_t>(values, "upper", error);
        if (stock && eligible && minimum && maximum && near_price && near_time &&
            lower && upper) encoded = itch50::encode(
                itch50::DirectListingPriceDiscovery{*common, *stock, *eligible,
                    *minimum, *maximum, *near_price, *near_time, *lower, *upper});
    } else if (type == "A") {
        const auto order = number<std::uint64_t>(values, "order", error);
        const auto side = character(values, "side", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto stock = text(values, "stock", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        if (order && side && shares && stock && price) {
            encoded = itch50::encode(itch50::AddOrder{
                *common, *order, *side, *shares, *stock, *price});
        }
    } else if (type == "F") {
        const auto order = number<std::uint64_t>(values, "order", error);
        const auto side = character(values, "side", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto stock = text(values, "stock", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        const auto attribution = text(values, "attribution", error);
        if (order && side && shares && stock && price && attribution) {
            encoded = itch50::encode(itch50::AddOrderWithAttribution{
                {*common, *order, *side, *shares, *stock, *price}, *attribution});
        }
    } else if (type == "E") {
        const auto order = number<std::uint64_t>(values, "order", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto match = number<std::uint64_t>(values, "match", error);
        if (order && shares && match) encoded = itch50::encode(
            itch50::OrderExecuted{*common, *order, *shares, *match});
    } else if (type == "C") {
        const auto order = number<std::uint64_t>(values, "order", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto match = number<std::uint64_t>(values, "match", error);
        const auto printable = character(values, "printable", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        if (order && shares && match && printable && price) {
            encoded = itch50::encode(itch50::OrderExecutedWithPrice{
                {*common, *order, *shares, *match}, *printable, *price});
        }
    } else if (type == "X") {
        const auto order = number<std::uint64_t>(values, "order", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        if (order && shares) encoded = itch50::encode(
            itch50::OrderCancel{*common, *order, *shares});
    } else if (type == "D") {
        const auto order = number<std::uint64_t>(values, "order", error);
        if (order) encoded = itch50::encode(itch50::OrderDelete{*common, *order});
    } else if (type == "U") {
        const auto original = number<std::uint64_t>(values, "original", error);
        const auto replacement = number<std::uint64_t>(values, "replacement", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        if (original && replacement && shares && price) encoded = itch50::encode(
            itch50::OrderReplace{
                *common, *original, *replacement, *shares, *price});
    } else if (type == "P") {
        const auto side = character(values, "side", error);
        const auto shares = number<std::uint32_t>(values, "shares", error);
        const auto stock = text(values, "stock", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        const auto match = number<std::uint64_t>(values, "match", error);
        if (side && shares && stock && price && match) encoded = itch50::encode(
            itch50::NonCrossTrade{
                *common, *side, *shares, *stock, *price, *match});
    } else if (type == "Q") {
        const auto shares = number<std::uint64_t>(values, "shares", error);
        const auto stock = text(values, "stock", error);
        const auto price = number<std::uint32_t>(values, "price", error);
        const auto match = number<std::uint64_t>(values, "match", error);
        const auto cross = character(values, "cross", error);
        if (shares && stock && price && match && cross) encoded = itch50::encode(
            itch50::CrossTrade{*common, *shares, *stock, *price, *match, *cross});
    } else if (type == "B") {
        const auto match = number<std::uint64_t>(values, "match", error);
        if (match) encoded = itch50::encode(itch50::BrokenTrade{*common, *match});
    } else if (type == "I") {
        const auto paired = number<std::uint64_t>(values, "paired", error);
        const auto imbalance = number<std::uint64_t>(values, "imbalance", error);
        const auto direction = character(values, "direction", error);
        const auto stock = text(values, "stock", error);
        const auto far = number<std::uint32_t>(values, "far", error);
        const auto near = number<std::uint32_t>(values, "near", error);
        const auto current = number<std::uint32_t>(values, "current", error);
        const auto cross = character(values, "cross", error);
        const auto variation = character(values, "variation", error);
        if (paired && imbalance && direction && stock && far && near && current &&
            cross && variation) encoded = itch50::encode(
                itch50::NetOrderImbalance{*common, *paired, *imbalance, *direction,
                    *stock, *far, *near, *current, *cross, *variation});
    } else if (type == "N") {
        const auto stock = text(values, "stock", error);
        const auto interest = character(values, "interest", error);
        if (stock && interest) encoded = itch50::encode(
            itch50::RetailInterest{*common, *stock, *interest});
    } else {
        error = DslError::UnsupportedMessage;
        return {};
    }
    if (error != DslError::None) return {};
    if (!values.empty()) {
        error = DslError::UnexpectedField;
        return {};
    }
    if (!encoded) error = DslError::InvalidValue;
    return encoded;
}

ScenarioParseResult failure(DslError error, std::size_t line,
                            std::string detail) {
    return {{}, error, line, std::move(detail)};
}

}  // namespace

ScenarioParseResult parse_scenario(std::string_view text) {
    Scenario scenario;
    ScenarioPacket* packet = nullptr;
    std::string active_session;
    const auto packet_complete = [&packet]() noexcept {
        return packet == nullptr ||
               packet->kind != ScenarioPacketKind::Data ||
               !packet->messages.empty();
    };
    bool ended = false;
    bool packet_faulted = false;
    bool packet_repeated = false;
    std::size_t line_number = 0;
    while (!text.empty()) {
        ++line_number;
        const auto newline = text.find('\n');
        const auto raw = text.substr(0, newline);
        text = newline == std::string_view::npos
            ? std::string_view{} : text.substr(newline + 1);
        const auto line = tokenize(raw);
        if (line.error != DslError::None) {
            return failure(line.error, line_number, "unterminated quoted value");
        }
        if (line.tokens.empty()) continue;
        if (ended) return failure(DslError::InvalidOrder, line_number,
                                  "content after end directive");
        const std::string_view command = line.tokens.front();
        if (command == "session") {
            if (line.tokens.size() != 2 || line.tokens[1].size() != 10 ||
                (!active_session.empty() && packet == nullptr) ||
                !packet_complete()) {
                return failure(DslError::InvalidDirective, line_number,
                               "session requires an exact 10-byte value between packets");
            }
            active_session = line.tokens[1];
            if (scenario.session.empty()) scenario.session = active_session;
            packet = nullptr;
            continue;
        }
        if (command == "packet" || command == "heartbeat" ||
            command == "end_session") {
            if (active_session.empty()) {
                return failure(DslError::InvalidOrder, line_number,
                               "session must precede packet");
            }
            if (!packet_complete()) {
                return failure(DslError::InvalidOrder, line_number,
                               "previous data packet has no messages");
            }
            DslError error = DslError::None;
            auto parsed = fields(line.tokens, 1, error);
            if (!parsed) return failure(error, line_number, "invalid packet fields");
            const auto sequence = number<std::uint64_t>(*parsed, "sequence", error);
            if (!sequence || !parsed->empty()) {
                const auto packet_error = sequence
                    ? DslError::UnexpectedField
                    : error == DslError::None ? DslError::MissingField : error;
                return failure(packet_error, line_number,
                               "packet directive requires only sequence");
            }
            const auto kind = command == "packet"
                ? ScenarioPacketKind::Data
                : command == "heartbeat"
                    ? ScenarioPacketKind::Heartbeat
                    : ScenarioPacketKind::EndOfSession;
            if (scenario.packets.size() == maximum_scenario_packets) {
                return failure(DslError::InvalidValue, line_number,
                               "scenario packet limit exceeded");
            }
            scenario.packets.push_back(
                {*sequence, {}, kind, {}, active_session, std::nullopt});
            packet = &scenario.packets.back();
            packet_faulted = false;
            packet_repeated = false;
            continue;
        }
        if (command == "fault") {
            if (packet == nullptr || !packet_complete() || packet_repeated) {
                return failure(DslError::InvalidOrder, line_number,
                               "fault requires a complete packet");
            }
            DslError error = DslError::None;
            auto parsed = fields(line.tokens, 1, error);
            if (!parsed) return failure(error, line_number, "invalid fault fields");
            const auto layer_text = take(*parsed, "layer");
            if (!layer_text) error = DslError::MissingField;
            MutationLayer layer = MutationLayer::MoldUdp64;
            if (layer_text && *layer_text == "ethernet") {
                layer = MutationLayer::Ethernet;
            } else if (!layer_text || *layer_text != "mold") {
                error = DslError::InvalidValue;
            }
            ScenarioMutation mutation;
            mutation.layer = layer;
            if (parsed->contains("truncate")) {
                const auto count = number<std::uint32_t>(
                    *parsed, "truncate", error);
                if (!count || *count == 0) error = DslError::InvalidValue;
                else {
                    mutation.kind = MutationKind::Truncate;
                    mutation.offset_or_count = *count;
                }
            } else {
                const auto offset = number<std::uint32_t>(
                    *parsed, "offset", error);
                const auto value = number<std::uint16_t>(
                    *parsed, "value", error);
                if (offset && value && *value <= 0xff) {
                    mutation.kind = MutationKind::SetByte;
                    mutation.offset_or_count = *offset;
                    mutation.value = static_cast<std::uint8_t>(*value);
                } else if (value && *value > 0xff) {
                    error = DslError::InvalidValue;
                }
            }
            if (error != DslError::None || !parsed->empty()) {
                const auto fault_error = error != DslError::None
                    ? error : DslError::UnexpectedField;
                return failure(fault_error, line_number, "invalid fault");
            }
            packet->mutations.push_back(mutation);
            packet_faulted = true;
            continue;
        }
        if (command == "repeat") {
            if (packet == nullptr || !packet_complete() || packet_repeated) {
                return failure(DslError::InvalidOrder, line_number,
                               "repeat requires one complete unrepeated packet");
            }
            DslError error = DslError::None;
            auto parsed = fields(line.tokens, 1, error);
            if (!parsed) {
                return failure(error, line_number, "invalid repeat fields");
            }
            const auto count = number<std::uint64_t>(*parsed, "count", error);
            const auto interval = number<std::uint64_t>(
                *parsed, "interval_ns", error);
            if (!count || *count == 0 || !interval) {
                if (error == DslError::None) error = DslError::InvalidValue;
            }
            if (error != DslError::None || !parsed->empty()) {
                const auto repeat_error = error != DslError::None
                    ? error : DslError::UnexpectedField;
                return failure(repeat_error, line_number, "invalid repeat");
            }
            if (*count > maximum_scenario_packets - scenario.packets.size()) {
                return failure(DslError::InvalidValue, line_number,
                               "scenario packet limit exceeded");
            }
            const std::uint64_t sequence_step =
                packet->kind == ScenarioPacketKind::Data
                    ? packet->messages.size() : 0;
            if (sequence_step != 0 &&
                *count > (std::numeric_limits<std::uint64_t>::max() -
                          packet->first_sequence) / sequence_step) {
                return failure(DslError::InvalidValue, line_number,
                               "repeat sequence overflow");
            }
            const ScenarioPacket pattern = *packet;
            scenario.packets.reserve(
                scenario.packets.size() + static_cast<std::size_t>(*count));
            for (std::uint64_t index = 1; index <= *count; ++index) {
                auto copy = pattern;
                copy.first_sequence += index * sequence_step;
                copy.delay_before_ns = *interval;
                scenario.packets.push_back(std::move(copy));
            }
            packet = &scenario.packets.back();
            packet_faulted = true;
            packet_repeated = true;
            continue;
        }
        if (command == "end") {
            if (line.tokens.size() != 1 || scenario.session.empty() ||
                packet == nullptr || !packet_complete()) {
                return failure(DslError::InvalidDirective, line_number,
                               "end requires a non-empty scenario");
            }
            ended = true;
            continue;
        }
        if (packet == nullptr || packet->kind != ScenarioPacketKind::Data ||
            packet_faulted) {
            return failure(DslError::InvalidOrder, line_number,
                           "message requires an open packet");
        }
        DslError error = DslError::None;
        auto parsed = fields(line.tokens, 1, error);
        if (!parsed) return failure(error, line_number, "invalid message fields");
        auto encoded = encode_message(command, *parsed, error);
        if (error != DslError::None) {
            return failure(error, line_number, "invalid " + std::string(command));
        }
        packet->messages.push_back(std::move(encoded.bytes));
    }
    if (!ended) return failure(DslError::InvalidOrder, line_number,
                               "missing end directive");
    return {std::move(scenario), DslError::None, 0, {}};
}

}  // namespace lob::sim
