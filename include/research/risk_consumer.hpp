#pragma once
#include "research/risk_diagnostics.hpp"
#include "research/risk_state.hpp"
namespace research::risk_consumer {
inline constexpr std::uint32_t schema = 1;
enum class Reason : std::uint8_t {
    ready,
    unsupported,
    malformed,
    incoherent,
    unfinished,
    boot,
    service,
    market,
    model,
    costs,
    decision,
    producer,
    native,
    permission,
    constraints,
    no_action,
    changed,
    expired,
    clock,
    guard,
    duplicate_id,
    account_rejected
};
struct Stamp final {
    Identity identity{};
    std::uint64_t source_sequence{}, account_sequence{}, account_digest{}, decision{},
        publication{}, native{}, boot{}, calibration{};
    Time source_time{}, account_time{};
    constexpr bool operator==(const Stamp&) const noexcept = default;
};
struct Context final {
    Stamp stamp{};
    Time now{}, increase_until{}, reduce_until{}, service_until{UINT64_MAX};
    Permission permission{};
    bool market_ready{}, producer_enabled{}, service_required{}, requires_boot{}, poisoned{};
};
struct Frame final {
    std::uint32_t version{schema};
    risk_state::State risk{};
    risk_diagnostics::State diagnostics{};
    Context context{};
};
struct Request final {
    std::uint64_t order_id{};
    Quantity maximum{max_policy_quantity};
    constexpr bool operator==(const Request&) const noexcept = default;
};
struct Intent final {
    Status status{Status::unavailable};
    Reason reason{Reason::unsupported};
    Stamp stamp{};
    Request request{};
    Time made_at{}, valid_until{};
    Side side{Side::buy};
    Quantity quantity{}, runtime_delta{};
    std::uint32_t risk_incidents{};
    std::uint64_t producer_incidents{};
    constexpr bool operator==(const Intent&) const noexcept = default;
};
struct Check final {
    Status status{Status::unavailable};
    Reason reason{Reason::unsupported};
};
// A bounded intent from the existing C01/M5 suggestion. No reservation, debit,
// fill or transport authorization is created by these pure functions.
[[nodiscard]] Intent prepare(const Frame&, Request) noexcept;
[[nodiscard]] Check validate(const Frame&, const Intent&) noexcept;
} // namespace research::risk_consumer
