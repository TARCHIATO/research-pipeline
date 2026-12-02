#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace kinetic::contract {

inline constexpr std::uint32_t kSchemaMagic = 0x4B494E45U;
inline constexpr std::uint16_t kSchemaVersion = 1U;
inline constexpr std::uint64_t kSequenceNone =
    std::numeric_limits<std::uint64_t>::max();

enum class EventType : std::uint8_t {
    Invalid = 0,
    Add = 1,
    Cancel = 2,
    Execute = 3,
    Delete = 4,
    Replace = 5,
};

enum class Side : std::uint8_t {
    Undefined = 0,
    Bid = 1,
    Ask = 2,
};

enum RecordFlags : std::uint16_t {
    FlagNone = 0U,
    FlagHidden = 1U << 0U,
    FlagAttributed = 1U << 1U,
    FlagCross = 1U << 2U,
    FlagBroken = 1U << 3U,
    FlagPriceRelative = 1U << 4U,
    FlagHasSignalPayload = 1U << 5U,
};

struct alignas(64) CanonicalRecord final {
    std::uint64_t kinetic_sequence{};
    std::uint64_t feed_sequence{};
    std::uint64_t receive_ts_ns{};
    std::uint64_t engine_pub_ts_ns{};
    std::uint32_t instrument_id{};
    std::int32_t price_ticks{};
    std::uint64_t order_id{};
    std::uint64_t size_lots{};
    EventType event_type{EventType::Invalid};
    Side side{Side::Undefined};
    std::uint16_t flags{FlagNone};
    std::array<std::byte, 68U> signal_payload{};
};

static_assert(sizeof(CanonicalRecord) == 128U);
static_assert(alignof(CanonicalRecord) == 64U);
static_assert(offsetof(CanonicalRecord, kinetic_sequence) == 0U);
static_assert(offsetof(CanonicalRecord, feed_sequence) == 8U);
static_assert(offsetof(CanonicalRecord, receive_ts_ns) == 16U);
static_assert(offsetof(CanonicalRecord, engine_pub_ts_ns) == 24U);
static_assert(offsetof(CanonicalRecord, instrument_id) == 32U);
static_assert(offsetof(CanonicalRecord, price_ticks) == 36U);
static_assert(offsetof(CanonicalRecord, order_id) == 40U);
static_assert(offsetof(CanonicalRecord, size_lots) == 48U);
static_assert(offsetof(CanonicalRecord, event_type) == 56U);
static_assert(offsetof(CanonicalRecord, side) == 57U);
static_assert(offsetof(CanonicalRecord, flags) == 58U);
static_assert(offsetof(CanonicalRecord, signal_payload) == 60U);

struct SignalPayloadView final {
    float drift{};
    float imbalance{};
    float shear_trace{};
    float pressure{};
    float support_score{};
    std::uint32_t risk_flags{};
    std::uint32_t ood_score{};
};

[[nodiscard]] bool isFinite(const CanonicalRecord& record) noexcept;
[[nodiscard]] bool hasKnownEventType(EventType type) noexcept;
[[nodiscard]] bool hasKnownSide(Side side) noexcept;
[[nodiscard]] bool validate(const CanonicalRecord& record) noexcept;

}  // namespace kinetic::contract
