#pragma once
#include <cstdint>
#include <type_traits>

namespace research {
inline constexpr std::uint32_t schema_version = 1;
template <class Tag, class Rep> struct Scalar final {
    Rep value{};
    constexpr bool operator==(const Scalar&) const noexcept = default;
};
using Money = Scalar<struct MoneyTag, std::int64_t>;       // 10^-6 currency units
using Price = Scalar<struct PriceTag, std::int64_t>;       // 10^-6 currency / asset
using Quantity = Scalar<struct QuantityTag, std::int64_t>; // indivisible assets
using Ticks = Scalar<struct TicksTag, std::int64_t>;
using Lots = Scalar<struct LotsTag, std::int64_t>;
using Time = Scalar<struct TimeTag, std::uint64_t>; // monotonic ns
using Duration = Scalar<struct DurationTag, std::uint64_t>;
inline constexpr std::int64_t money_scale = 1'000'000;
inline constexpr std::int64_t max_policy_quantity = 1'000'000'000;

enum class Status : std::uint8_t {
    ok,
    invalid,
    overflow,
    duplicate,
    conflict,
    capacity,
    unknown_order,
    wrong_state,
    overfill,
    future,
    stale,
    incompatible,
    gap,
    unavailable,
    infeasible,
    unsupported
};
template <class T> struct Result final {
    T value{};
    Status status{Status::invalid};
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == Status::ok;
    }
};
enum class Mode : std::uint8_t { directional, parent_execution };
enum class Side : std::uint8_t { buy, sell };
enum class Quality : std::uint8_t { valid, degraded, invalid };
struct Identity final {
    std::uint64_t session{};
    std::uint64_t generation{};
    std::uint32_t instrument{};
    constexpr bool operator==(const Identity&) const noexcept = default;
};
struct Stamp final {
    Identity identity{};
    std::uint64_t sequence{};
    Time exchange{}; // no subtraction from local time without a clock model
    Time available{};
    Quality quality{Quality::invalid};
    bool full_snapshot{};
    constexpr bool operator==(const Stamp&) const noexcept = default;
};
struct Observation final {
    Stamp stamp{};
    Price bid{}, ask{};
    Quantity bid_size{}, ask_size{};
    constexpr bool operator==(const Observation&) const noexcept = default;
};
struct Forecast final {
    Stamp basis{};
    Time available{}, valid_until{};
    Duration horizon{};
    double mean_change{}; // currency / asset over horizon after action latency
    double variance{};    // currency^2 / asset^2 over that same horizon
    double ambiguity{};   // currency / asset, not a probability
    std::uint64_t model_version{};
};
struct Decision final {
    std::uint64_t id{};
    Stamp basis{};
    Time created{};
    Quantity target{};
    Status status{Status::invalid};
    std::uint64_t parent_id{};
};
enum class OrderState : std::uint8_t {
    submitted,
    accepted,
    cancel_pending,
    canceled,
    filled,
    rejected,
    reconciliation_required,
    closed
};
struct OrderRequest final {
    std::uint64_t id{}, decision_id{};
    Identity identity{};
    Side side{Side::buy};
    Quantity quantity{};
    Time sent{};
    std::uint64_t parent_id{};
    constexpr bool operator==(const OrderRequest&) const noexcept = default;
};
struct Fill final {
    std::uint64_t id{}, order_id{};
    Identity identity{};
    Quantity quantity{}; // strictly positive; direction comes from the order
    Price price{};
    Money fees{}; // can be negative for an explicit rebate
    Time exchange{}, available{};
    constexpr bool operator==(const Fill&) const noexcept = default;
};
static_assert(std::is_trivially_copyable_v<Observation>);
static_assert(std::is_trivially_copyable_v<Forecast>);
} // namespace research
