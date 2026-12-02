#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

#include "lob/domain/StrongId.h"

namespace lob::domain {

struct FeedIdTag;
struct ChannelIdTag;
struct InstrumentIdTag;
struct VenueInstrumentIdTag;
struct OrderIdTag;
struct MatchIdTag;
struct FeedSequenceTag;
struct PublicationSequenceTag;
struct TradingDayTag;
struct ExchangeTimestampTag;
struct CaptureTimestampTag;
struct ReceiveTimestampTag;
struct ProcessTimestampTag;
struct QuantityTag;
struct VenueTrackingNumberTag;

using FeedId = StrongId<FeedIdTag, std::uint16_t>;
using ChannelId = StrongId<ChannelIdTag, std::uint16_t>;
using InstrumentId = StrongId<InstrumentIdTag, std::uint32_t>;
using VenueInstrumentId = StrongId<VenueInstrumentIdTag, std::uint32_t>;
using OrderId = StrongId<OrderIdTag, std::uint64_t>;
using MatchId = StrongId<MatchIdTag, std::uint64_t>;
using FeedSequence = StrongId<FeedSequenceTag, std::uint64_t>;
using PublicationSequence = StrongId<PublicationSequenceTag, std::uint64_t>;
using TradingDay = StrongId<TradingDayTag, std::uint32_t>;
using ExchangeTimestamp = StrongId<ExchangeTimestampTag, std::uint64_t>;
using CaptureTimestamp = StrongId<CaptureTimestampTag, std::uint64_t>;
using ReceiveTimestamp = StrongId<ReceiveTimestampTag, std::uint64_t>;
using ProcessTimestamp = StrongId<ProcessTimestampTag, std::uint64_t>;
using Quantity = StrongId<QuantityTag, std::uint64_t>;
using VenueTrackingNumber = StrongId<VenueTrackingNumberTag, std::uint16_t>;

// BoundedText owns its bytes and never allocates. It represents validated
// protocol text without assuming null termination or trimming padding.
template <std::size_t Capacity>
class BoundedText final {
    static_assert(Capacity > 0 && Capacity <= 255);

public:
    constexpr BoundedText() noexcept = default;

    [[nodiscard]] static constexpr std::optional<BoundedText> from(
        std::string_view text) noexcept {
        if (text.size() > Capacity) {
            return std::nullopt;
        }

        BoundedText result;
        result.size_ = static_cast<std::uint8_t>(text.size());
        for (std::size_t index = 0; index < text.size(); ++index) {
            result.bytes_[index] = text[index];
        }
        return result;
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return {bytes_.data(), size_};
    }

    [[nodiscard]] constexpr std::size_t size() const noexcept {
        return size_;
    }

    [[nodiscard]] friend constexpr bool operator==(
        const BoundedText&,
        const BoundedText&) noexcept = default;

private:
    std::array<char, Capacity> bytes_{};
    std::uint8_t size_{};
};

using Symbol = BoundedText<16>;
using ParticipantCode = BoundedText<8>;
using ReasonCode = BoundedText<8>;
using VenueCode = BoundedText<4>;

// MoldUDP64 session identifiers are fixed-width byte identities. Trailing
// spaces and zero bytes are significant and must never be trimmed implicitly.
class SessionId final {
public:
    static constexpr std::size_t width = 10;
    using Storage = std::array<char, width>;

    constexpr SessionId() noexcept = default;
    explicit constexpr SessionId(Storage bytes) noexcept : bytes_(bytes) {}

    [[nodiscard]] static constexpr std::optional<SessionId> from_text(
        std::string_view text) noexcept {
        if (text.size() != width) {
            return std::nullopt;
        }

        Storage bytes{};
        for (std::size_t index = 0; index < width; ++index) {
            bytes[index] = text[index];
        }
        return SessionId{bytes};
    }

    [[nodiscard]] constexpr const Storage& bytes() const noexcept {
        return bytes_;
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return std::string_view{bytes_.data(), bytes_.size()};
    }

    [[nodiscard]] friend constexpr bool operator==(
        const SessionId&,
        const SessionId&) noexcept = default;

    [[nodiscard]] friend constexpr auto operator<=> (
        const SessionId&,
        const SessionId&) noexcept = default;

private:
    Storage bytes_{};
};

// Authoritative prices are fixed-point integers. Comparing unlike scales is
// intentionally explicit so that a future adapter cannot silently order 1.20
// and 1.200 by their raw mantissas.
class Price final {
public:
    using Mantissa = std::int64_t;
    using Scale = std::uint8_t;
    static constexpr Scale maximum_scale = 18;

    constexpr Price() noexcept = default;

    [[nodiscard]] static constexpr std::optional<Price> from(
        Mantissa mantissa,
        Scale scale) noexcept {
        if (scale > maximum_scale) {
            return std::nullopt;
        }
        return Price{mantissa, scale};
    }

    [[nodiscard]] constexpr Mantissa mantissa() const noexcept {
        return mantissa_;
    }

    [[nodiscard]] constexpr Scale scale() const noexcept {
        return scale_;
    }

    [[nodiscard]] constexpr bool has_same_scale(Price other) const noexcept {
        return scale_ == other.scale_;
    }

    [[nodiscard]] constexpr std::optional<std::strong_ordering> compare(
        Price other) const noexcept {
        if (!has_same_scale(other)) {
            return std::nullopt;
        }
        return mantissa_ <=> other.mantissa_;
    }

    [[nodiscard]] friend constexpr bool operator==(
        Price,
        Price) noexcept = default;

private:
    constexpr Price(Mantissa mantissa, Scale scale) noexcept
        : mantissa_(mantissa), scale_(scale) {}

    Mantissa mantissa_{};
    Scale scale_{};
};

enum class Side : std::uint8_t {
    Buy,
    Sell,
};

enum class StateValidity : std::uint8_t {
    Initializing,
    Valid,
    Recovering,
    Quarantined,
    Rebuilding,
    Closed,
};

static_assert(std::is_trivially_copyable_v<SessionId>);
static_assert(std::is_trivially_copyable_v<Price>);
static_assert(std::is_trivially_copyable_v<Symbol>);
static_assert(!std::is_convertible_v<OrderId, MatchId>);
static_assert(!std::is_convertible_v<FeedSequence, PublicationSequence>);

}  // namespace lob::domain
