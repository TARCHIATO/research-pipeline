#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "core/LobEngine.h"
#include "core/PortableBinary.h"
#include "protocol/StockDirectory.h"

namespace core::snapshot {

enum class RecordKind : std::uint8_t {
    Instrument = 1,
    Order = 2,
    StockDirectory = 3,
    Match = 4,
    Event = 5,
};

struct StockDirectoryRecord final {
    std::uint32_t stock_locate = 0;
    protocol::InstrumentInfo instrument;
};

struct MatchRecord final {
    std::uint64_t match_id = 0;
    LobEngine::MatchState state;
};

using StructuralRecord = std::variant<
    LobEngine::SnapshotInstrument,
    LobEngine::SnapshotOrder,
    StockDirectoryRecord,
    MatchRecord,
    lob::domain::NormalizedEvent>;

struct DecodeResult final {
    std::optional<StructuralRecord> record;
    portable::DecodeError error = portable::DecodeError::None;
    std::size_t consumed = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return record.has_value();
    }
};

class SnapshotRecordCodec final {
public:
    static constexpr std::size_t frame_header_size = 5;
    static constexpr std::size_t maximum_payload_size = 1024;

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        const StructuralRecord& record);

    // Decodes exactly one framed record and reports its byte count so a caller
    // can walk a bounded record stream without copying payloads.
    [[nodiscard]] static DecodeResult decode_one(
        std::span<const std::uint8_t> bytes) noexcept;
};

}  // namespace core::snapshot
