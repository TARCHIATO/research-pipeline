#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "sim/PacketEncoder.h"
#include "sim/ScenarioMutation.h"

namespace lob::sim {

enum class ScenarioPacketKind : std::uint8_t {
    Data,
    Heartbeat,
    EndOfSession,
};

struct ScenarioPacket final {
    std::uint64_t first_sequence = 0;
    std::vector<Bytes> messages;
    ScenarioPacketKind kind = ScenarioPacketKind::Data;
    std::vector<ScenarioMutation> mutations;
    std::string session;
    std::optional<std::uint64_t> delay_before_ns;
};

struct Scenario final {
    std::string session;
    std::vector<ScenarioPacket> packets;
};

enum class DslError : std::uint8_t {
    None,
    InvalidSyntax,
    InvalidDirective,
    InvalidValue,
    DuplicateField,
    MissingField,
    UnexpectedField,
    InvalidOrder,
    UnsupportedMessage,
    UnterminatedQuote,
};

struct ScenarioParseResult final {
    Scenario scenario;
    DslError error = DslError::None;
    std::size_t line = 0;
    std::string detail;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == DslError::None;
    }
};

// Grammar:
//   session <exact-10-byte-id>  # first session or switch between packets
//   packet sequence=<unsigned-64>
//   <ITCH-type> key=value ...
//   heartbeat sequence=<unsigned-64>
//   end_session sequence=<unsigned-64>
//   fault layer=<mold|ethernet> truncate=<positive-byte-count>
//   fault layer=<mold|ethernet> offset=<zero-based-byte> value=<0..255>
//   repeat count=<additional-packets> interval_ns=<delay-before-each-copy>
//   end
// Blank lines and lines beginning with '#' are ignored. Values containing
// whitespace use double quotes; escaping and duplicate keys are forbidden.
[[nodiscard]] ScenarioParseResult parse_scenario(std::string_view text);

}  // namespace lob::sim
