#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "lob/domain/SourceContext.h"

namespace core::portable {

// Canonical persistence encoding: unsigned integers are little-endian, signed
// integers retain their exact bit pattern, booleans are 0/1, optionals use one
// presence byte, and bounded text uses one length byte followed by owned bytes.
enum class DecodeError : std::uint8_t {
    None,
    Truncated,
    InvalidBoolean,
    InvalidText,
    InvalidPrice,
    InvalidRecord,
    UnsupportedRecord,
    RecordTooLarge,
    TrailingBytes,
};

class BinaryWriter final {
public:
    explicit BinaryWriter(std::size_t reserve_bytes = 0) {
        bytes_.reserve(reserve_bytes);
    }

    void u8(std::uint8_t value) { bytes_.push_back(value); }

    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8));
    }

    void u32(std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void u64(std::uint64_t value) {
        for (unsigned shift = 0; shift < 64; shift += 8) {
            u8(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void i64(std::int64_t value) { u64(std::bit_cast<std::uint64_t>(value)); }
    void boolean(bool value) { u8(value ? 1 : 0); }

    void raw(std::span<const std::uint8_t> bytes) {
        bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
    }

    template <typename StrongIdentifier>
    void strong(StrongIdentifier identifier) {
        using Representation = typename StrongIdentifier::representation_type;
        static_assert(std::is_unsigned_v<Representation>);
        if constexpr (sizeof(Representation) == 2) {
            u16(identifier.value());
        } else if constexpr (sizeof(Representation) == 4) {
            u32(identifier.value());
        } else {
            static_assert(sizeof(Representation) == 8);
            u64(identifier.value());
        }
    }

    template <typename StrongIdentifier>
    void optional_strong(const std::optional<StrongIdentifier>& identifier) {
        boolean(identifier.has_value());
        if (identifier) strong(*identifier);
    }

    template <std::size_t Capacity>
    void text(const lob::domain::BoundedText<Capacity>& value) {
        u8(static_cast<std::uint8_t>(value.size()));
        raw(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(value.view().data()),
            value.size()});
    }

    void price(lob::domain::Price value) {
        i64(value.mantissa());
        u8(value.scale());
    }

    void source_context(const lob::domain::SourceContext& value) {
        source_identity(value.source);
        strong(value.feed_sequence);
        strong(value.exchange_timestamp);
        optional_strong(value.capture_timestamp);
        optional_strong(value.receive_timestamp);
        optional_strong(value.venue_instrument_id);
        optional_strong(value.tracking_number);
    }

    void source_identity(const lob::domain::SourceIdentity& value) {
        strong(value.feed_id);
        strong(value.channel_id);
        raw(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(
                value.session_id.bytes().data()),
            value.session_id.bytes().size()});
        strong(value.trading_day);
    }

    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept {
        return bytes_;
    }

    [[nodiscard]] std::vector<std::uint8_t> take() noexcept {
        return std::move(bytes_);
    }

private:
    std::vector<std::uint8_t> bytes_;
};

class BinaryReader final {
public:
    explicit BinaryReader(std::span<const std::uint8_t> bytes) noexcept
        : bytes_(bytes) {}

    bool u8(std::uint8_t& value) noexcept {
        if (!available(1)) return fail(DecodeError::Truncated);
        value = bytes_[offset_++];
        return true;
    }

    bool u16(std::uint16_t& value) noexcept {
        std::uint64_t decoded = 0;
        if (!unsigned_integer(decoded, 2)) return false;
        value = static_cast<std::uint16_t>(decoded);
        return true;
    }

    bool u32(std::uint32_t& value) noexcept {
        std::uint64_t decoded = 0;
        if (!unsigned_integer(decoded, 4)) return false;
        value = static_cast<std::uint32_t>(decoded);
        return true;
    }

    bool u64(std::uint64_t& value) noexcept {
        return unsigned_integer(value, 8);
    }

    bool i64(std::int64_t& value) noexcept {
        std::uint64_t bits = 0;
        if (!u64(bits)) return false;
        value = std::bit_cast<std::int64_t>(bits);
        return true;
    }

    bool boolean(bool& value) noexcept {
        std::uint8_t byte = 0;
        if (!u8(byte)) return false;
        if (byte > 1) return fail(DecodeError::InvalidBoolean);
        value = byte != 0;
        return true;
    }

    bool raw(std::span<std::uint8_t> output) noexcept {
        if (!available(output.size())) return fail(DecodeError::Truncated);
        for (std::size_t index = 0; index < output.size(); ++index) {
            output[index] = bytes_[offset_ + index];
        }
        offset_ += output.size();
        return true;
    }

    bool view(std::size_t size,
              std::span<const std::uint8_t>& output) noexcept {
        if (!available(size)) return fail(DecodeError::Truncated);
        output = bytes_.subspan(offset_, size);
        offset_ += size;
        return true;
    }

    template <typename StrongIdentifier>
    bool strong(StrongIdentifier& identifier) noexcept {
        using Representation = typename StrongIdentifier::representation_type;
        static_assert(std::is_unsigned_v<Representation>);
        Representation value = 0;
        bool decoded = false;
        if constexpr (sizeof(Representation) == 2) {
            decoded = u16(value);
        } else if constexpr (sizeof(Representation) == 4) {
            decoded = u32(value);
        } else {
            static_assert(sizeof(Representation) == 8);
            decoded = u64(value);
        }
        if (decoded) identifier = StrongIdentifier{value};
        return decoded;
    }

    template <typename StrongIdentifier>
    bool optional_strong(std::optional<StrongIdentifier>& identifier) noexcept {
        bool present = false;
        if (!boolean(present)) return false;
        if (!present) {
            identifier.reset();
            return true;
        }
        StrongIdentifier value;
        if (!strong(value)) return false;
        identifier = value;
        return true;
    }

    template <std::size_t Capacity>
    bool text(lob::domain::BoundedText<Capacity>& value) noexcept {
        std::uint8_t size = 0;
        if (!u8(size)) return false;
        if (size > Capacity) return fail(DecodeError::InvalidText);
        if (!available(size)) return fail(DecodeError::Truncated);
        const auto parsed = lob::domain::BoundedText<Capacity>::from(
            std::string_view{reinterpret_cast<const char*>(bytes_.data() + offset_),
                             size});
        if (!parsed) return fail(DecodeError::InvalidText);
        value = *parsed;
        offset_ += size;
        return true;
    }

    bool price(lob::domain::Price& value) noexcept {
        std::int64_t mantissa = 0;
        std::uint8_t scale = 0;
        if (!i64(mantissa) || !u8(scale)) return false;
        const auto parsed = lob::domain::Price::from(mantissa, scale);
        if (!parsed) return fail(DecodeError::InvalidPrice);
        value = *parsed;
        return true;
    }

    bool source_context(lob::domain::SourceContext& value) noexcept {
        return source_identity(value.source) && strong(value.feed_sequence) &&
               strong(value.exchange_timestamp) &&
               optional_strong(value.capture_timestamp) &&
               optional_strong(value.receive_timestamp) &&
               optional_strong(value.venue_instrument_id) &&
               optional_strong(value.tracking_number);
    }

    bool source_identity(lob::domain::SourceIdentity& value) noexcept {
        lob::domain::SessionId::Storage session{};
        if (!strong(value.feed_id) || !strong(value.channel_id) ||
            !raw(std::span<std::uint8_t>{
                reinterpret_cast<std::uint8_t*>(session.data()), session.size()}) ||
            !strong(value.trading_day)) {
            return false;
        }
        value.session_id = lob::domain::SessionId{session};
        return true;
    }

    bool finish() noexcept {
        if (error_ != DecodeError::None) return false;
        if (offset_ != bytes_.size()) return fail(DecodeError::TrailingBytes);
        return true;
    }

    [[nodiscard]] DecodeError error() const noexcept { return error_; }
    [[nodiscard]] std::size_t consumed() const noexcept { return offset_; }
    [[nodiscard]] std::size_t remaining() const noexcept {
        return bytes_.size() - offset_;
    }

private:
    [[nodiscard]] bool available(std::size_t size) const noexcept {
        return error_ == DecodeError::None &&
               size <= bytes_.size() - offset_;
    }

    bool unsigned_integer(std::uint64_t& value, std::size_t size) noexcept {
        if (!available(size)) return fail(DecodeError::Truncated);
        value = 0;
        for (std::size_t index = 0; index < size; ++index) {
            value |= static_cast<std::uint64_t>(bytes_[offset_ + index]) <<
                     (index * 8);
        }
        offset_ += size;
        return true;
    }

    bool fail(DecodeError error) noexcept {
        if (error_ == DecodeError::None) error_ = error;
        return false;
    }

    std::span<const std::uint8_t> bytes_;
    std::size_t offset_ = 0;
    DecodeError error_ = DecodeError::None;
};

}  // namespace core::portable
