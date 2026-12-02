#ifndef CORE_INTERPRETATION_DELIVERY_CODEC_H
#define CORE_INTERPRETATION_DELIVERY_CODEC_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/BoundedInterpretationDeliveryQueue.h"

namespace core::interpretation {

enum class DeliveryRecordDecodeError : std::uint8_t {
    None,
    Truncated,
    InvalidMagic,
    UnsupportedVersion,
    UnsupportedType,
    InvalidHeader,
    RecordTooLarge,
    IntegrityMismatch,
    InvalidPayload,
};

struct DeliveryRecordCodecLimits final {
    std::uint32_t maximum_record_bytes =
        ProtocolCodec::maximum_frame_size + 80u;
};

struct DeliveryRecordDecodeResult final {
    std::optional<InterpretationDeliveryRecord> record;
    DeliveryRecordDecodeError error = DeliveryRecordDecodeError::None;
    std::size_t consumed = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return record.has_value() && error == DeliveryRecordDecodeError::None;
    }
};

// Integrity-checked outer framing for records crossing the client/downstream
// boundary. Typed payloads reuse ProtocolCodec instead of exposing C++ layout.
class InterpretationDeliveryRecordCodec final {
public:
    static constexpr std::uint16_t format_version = 1;
    static constexpr std::size_t header_size = 32;
    static constexpr std::size_t footer_size = 48;
    static constexpr std::size_t minimum_record_size =
        header_size + footer_size;

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        const InterpretationDeliveryRecord& record,
        const DeliveryRecordCodecLimits& limits = {});

    // Decodes one record and reports its exact consumed bytes. Additional
    // records may follow in the supplied span.
    [[nodiscard]] static DeliveryRecordDecodeResult decode_one(
        std::span<const std::uint8_t> bytes,
        const DeliveryRecordCodecLimits& limits = {}) noexcept;
};

}  // namespace core::interpretation

#endif
