#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/PortableBinary.h"
#include "lob/domain/NormalizedEvent.h"

namespace core::journal {

struct JournalBatchLimits final {
    std::uint64_t maximum_batch_bytes = UINT64_C(16) << 20;
    std::uint32_t maximum_event_bytes = 4096;
    std::uint32_t maximum_event_count = 65'536;
};

struct DecodedJournalBatch final {
    std::uint64_t first_journal_sequence = 0;
    std::uint64_t last_journal_sequence = 0;
    lob::domain::SourceIdentity source{};
    std::vector<lob::domain::NormalizedEvent> events;
};

struct BatchDecodeResult final {
    std::optional<DecodedJournalBatch> batch;
    portable::DecodeError error = portable::DecodeError::None;
    std::size_t consumed = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return batch.has_value();
    }
};

class JournalBatchCodec final {
public:
    static constexpr std::uint32_t format_version = 2;
    static constexpr std::size_t header_size = 80;
    static constexpr std::size_t footer_size = 48;
    static constexpr std::size_t minimum_batch_size = header_size + footer_size;

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        std::span<const lob::domain::NormalizedEvent> events,
        std::uint64_t first_journal_sequence,
        const JournalBatchLimits& limits = {});

    // Decodes one committed batch from the start of `bytes`. Trailing bytes may
    // contain another batch and are reported through `consumed`.
    [[nodiscard]] static BatchDecodeResult decode_one(
        std::span<const std::uint8_t> bytes,
        const JournalBatchLimits& limits = {}) noexcept;
};

}  // namespace core::journal
