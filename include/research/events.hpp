#pragma once
#include "research/simulation.hpp"
#include <array>
#include <cstddef>
#include <span>
namespace research {
// Existing event bytes stay v9. CostUpdate and RiskUpdate use exclusive payloads.
inline constexpr std::uint32_t event_schema_version = 9, cost_update_event_schema = 10,
                               risk_update_event_schema = 11;
inline constexpr std::uint32_t account_journal_schema = 9;
inline constexpr std::uint32_t legacy_config_schema = 9, cost_config_schema = 10,
                               parent_cost_config_schema = 11, cost_updates_config_schema = 12,
                               parent_cost_updates_config_schema = 13,
                               decision_variant_config_schema = 14, risk_control_config_schema = 15,
                               risk_pacing_config_schema = 16, risk_history_config_schema = 17,
                               native_forecast_config_schema = 18, closeout_config_schema = 19;
enum class EventKind : std::uint16_t {
    observation = 1,
    timer = 2,
    submit = 3,
    transmitted = 4,
    accepted = 5,
    rejected = 6,
    cancel_request = 7,
    cancel_transmitted = 8,
    cancel_accepted = 9,
    cancel_rejected = 10,
    fill = 11,
    fill_correction = 12,
    cash_posting = 13,
    order_closure = 14,
    account_reconciliation = 15,
    borrow_update = 16,
    native_control = 17,
    parent_start = 18,
    parent_cancel = 19,
    epoch_begin = 20,
    epoch_commit = 21,
    forecast = 22,
    cost_update = 23,
    risk_update = 24
};
struct Event final {
    std::uint64_t sequence{};
    Time available{};
    EventKind kind{EventKind::timer};
    Observation observation{};
    OrderRequest order{};
    Fill fill{};
    FillCorrection correction{};
    CashPosting cash{};
    OrderClosure closure{};
    AccountReconciliation reconciliation{};
    BorrowUpdate borrow{};
    NativeControl native{};
    ParentMandate parent{};
    ParentCancel parent_cancel{};
    EpochRequest epoch{};
    EpochCommit epoch_commit{};
    PublishedForecast forecast{};
    CostUpdate cost_update{};
    RiskUpdate risk_update{};
    std::uint64_t reference{}; // order ID, or cancel-attempt ID for cancel responses
    Time exchange{};
    constexpr bool operator==(const Event&) const noexcept = default;
};
template <std::size_t Capacity> struct Encoded final {
    std::array<std::byte, Capacity> bytes{};
    std::size_t size{};
    [[nodiscard]] std::span<const std::byte> view() const noexcept {
        return {bytes.data(), size};
    }
};
using EncodedEvent = Encoded<256>;
using EncodedConfig = Encoded<768>;
[[nodiscard]] Result<EncodedEvent> encode_event(const Event&) noexcept;
[[nodiscard]] Result<Event> decode_event(std::span<const std::byte>) noexcept;
[[nodiscard]] Result<EncodedConfig> encode_config(const PipelineConfig&) noexcept;
[[nodiscard]] Result<PipelineConfig> decode_config(std::span<const std::byte>) noexcept;
[[nodiscard]] std::uint64_t crc64(std::span<const std::byte>, std::uint64_t initial = 0) noexcept;
} // namespace research
