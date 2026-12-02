#include "core/JournalBatchCodec.h"

#include <array>
#include <limits>
#include <utility>

#include "core/JournalEventCodec.h"
#include "utils/Sha256.h"

namespace core::journal {
namespace {

using portable::BinaryReader;
using portable::BinaryWriter;
using portable::DecodeError;

constexpr std::array<std::uint8_t, 8> batch_magic{
    'L', 'O', 'B', 'J', 'N', 'L', '2', 0};
constexpr std::array<std::uint8_t, 8> commit_magic{
    'L', 'O', 'B', 'C', 'M', 'T', '2', 0};

lob::utils::Sha256::Digest digest(
    std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

BatchDecodeResult failure(DecodeError error) noexcept {
    return {std::nullopt, error, 0};
}

}  // namespace

std::optional<std::vector<std::uint8_t>> JournalBatchCodec::encode(
    std::span<const lob::domain::NormalizedEvent> events,
    std::uint64_t first_journal_sequence,
    const JournalBatchLimits& limits) {
    if (events.empty() || events.size() > limits.maximum_event_count ||
        events.size() > std::numeric_limits<std::uint32_t>::max() ||
        limits.maximum_batch_bytes < minimum_batch_size ||
        events.size() - 1 >
            std::numeric_limits<std::uint64_t>::max() - first_journal_sequence) {
        return std::nullopt;
    }
    const auto source = events.front().context.source;
    BinaryWriter payload;
    for (const auto& event : events) {
        if (event.context.source != source) return std::nullopt;
        BinaryWriter encoded_event;
        if (!JournalEventCodec::encode(event, encoded_event) ||
            encoded_event.bytes().size() > limits.maximum_event_bytes ||
            encoded_event.bytes().size() >
                std::numeric_limits<std::uint32_t>::max()) {
            return std::nullopt;
        }
        payload.u32(static_cast<std::uint32_t>(encoded_event.bytes().size()));
        payload.raw(encoded_event.bytes());
        if (payload.bytes().size() > limits.maximum_batch_bytes -
                                       minimum_batch_size) {
            return std::nullopt;
        }
    }

    const std::uint64_t total_bytes = minimum_batch_size + payload.bytes().size();
    if (total_bytes > std::numeric_limits<std::size_t>::max()) return std::nullopt;
    const std::uint64_t last_journal_sequence =
        first_journal_sequence + events.size() - 1;
    BinaryWriter header(header_size);
    header.raw(batch_magic);
    header.u32(format_version);
    header.u32(header_size);
    header.u64(total_bytes);
    header.u64(payload.bytes().size());
    header.u64(first_journal_sequence);
    header.u64(last_journal_sequence);
    header.u32(static_cast<std::uint32_t>(events.size()));
    header.u32(0);
    header.source_identity(source);
    constexpr std::array<std::uint8_t, 6> reserved{};
    header.raw(reserved);
    if (header.bytes().size() != header_size) return std::nullopt;

    BinaryWriter committed(total_bytes);
    committed.raw(header.bytes());
    committed.raw(payload.bytes());
    const auto batch_digest = digest(committed.bytes());
    committed.raw(batch_digest);
    committed.u64(total_bytes);
    committed.raw(commit_magic);  // Terminal bytes are the commit marker.
    if (committed.bytes().size() != total_bytes) return std::nullopt;
    return committed.take();
}

BatchDecodeResult JournalBatchCodec::decode_one(
    std::span<const std::uint8_t> bytes,
    const JournalBatchLimits& limits) noexcept {
    if (bytes.size() < header_size) return failure(DecodeError::Truncated);

    std::array<std::uint8_t, 8> decoded_magic{};
    std::array<std::uint8_t, 6> reserved{};
    lob::domain::SourceIdentity source{};
    std::uint32_t version = 0, decoded_header_size = 0, event_count = 0;
    std::uint32_t reserved_word = 0;
    std::uint64_t total_bytes = 0, payload_bytes = 0;
    std::uint64_t first_sequence = 0, last_sequence = 0;
    BinaryReader header{bytes.first(header_size)};
    if (!header.raw(decoded_magic) || !header.u32(version) ||
        !header.u32(decoded_header_size) || !header.u64(total_bytes) ||
        !header.u64(payload_bytes) || !header.u64(first_sequence) ||
        !header.u64(last_sequence) || !header.u32(event_count) ||
        !header.u32(reserved_word) || !header.source_identity(source) ||
        !header.raw(reserved) || !header.finish()) {
        return failure(header.error());
    }
    if (decoded_magic != batch_magic || version != format_version) {
        return failure(DecodeError::UnsupportedRecord);
    }
    if (decoded_header_size != header_size || reserved_word != 0 ||
        reserved != std::array<std::uint8_t, 6>{} || event_count == 0 ||
        total_bytes < minimum_batch_size ||
        payload_bytes != total_bytes - minimum_batch_size ||
        first_sequence > std::numeric_limits<std::uint64_t>::max() -
                             (event_count - 1) ||
        last_sequence != first_sequence + event_count - 1) {
        return failure(DecodeError::InvalidRecord);
    }
    if (event_count > limits.maximum_event_count ||
        total_bytes > limits.maximum_batch_bytes ||
        total_bytes > std::numeric_limits<std::size_t>::max()) {
        return failure(DecodeError::RecordTooLarge);
    }
    const auto frame_size = static_cast<std::size_t>(total_bytes);
    if (bytes.size() < frame_size) return failure(DecodeError::Truncated);

    const auto payload = bytes.subspan(header_size,
        static_cast<std::size_t>(payload_bytes));
    const auto footer_bytes = bytes.subspan(
        header_size + payload.size(), footer_size);
    lob::utils::Sha256::Digest stored_digest{};
    std::uint64_t footer_total = 0;
    std::array<std::uint8_t, 8> decoded_commit{};
    BinaryReader footer{footer_bytes};
    if (!footer.raw(stored_digest) || !footer.u64(footer_total) ||
        !footer.raw(decoded_commit) || !footer.finish()) {
        return failure(footer.error());
    }
    if (footer_total != total_bytes || decoded_commit != commit_magic ||
        stored_digest != digest(bytes.first(header_size + payload.size()))) {
        return failure(DecodeError::InvalidRecord);
    }

    DecodedJournalBatch decoded;
    decoded.first_journal_sequence = first_sequence;
    decoded.last_journal_sequence = last_sequence;
    decoded.source = source;
    decoded.events.reserve(event_count);
    BinaryReader payload_reader{payload};
    for (std::uint32_t index = 0; index < event_count; ++index) {
        std::uint32_t event_bytes = 0;
        if (!payload_reader.u32(event_bytes)) return failure(payload_reader.error());
        if (event_bytes > limits.maximum_event_bytes) {
            return failure(DecodeError::RecordTooLarge);
        }
        std::span<const std::uint8_t> encoded_event;
        if (!payload_reader.view(event_bytes, encoded_event)) {
            return failure(payload_reader.error());
        }
        BinaryReader event_reader{encoded_event};
        auto event = JournalEventCodec::decode(event_reader);
        if (!event) return failure(event.error);
        if (!event_reader.finish()) return failure(event_reader.error());
        if (event.event->context.source != source) {
            return failure(DecodeError::InvalidRecord);
        }
        decoded.events.push_back(std::move(*event.event));
    }
    if (!payload_reader.finish()) return failure(payload_reader.error());
    return {std::move(decoded), DecodeError::None, frame_size};
}

}  // namespace core::journal
