#pragma once
#include "research/forecast_publisher.hpp"
#include "research/session.hpp"
#include <memory>
namespace research::economic {
enum class Policy : std::uint8_t { learned, zero_reference };
struct Config final {
    Duration latency{200000}, horizon{1000000};
    Money fee_per_asset{10};
    Policy policy{Policy::learned};
    std::size_t points{2048};
    CostRuntimeConfig cost_runtime{};
};
struct Row final {
    std::uint64_t index{}, events{}, digest{}, submits{}, fills{}, cancel_replies{};
    Observation quote{};
    PublishedForecast forecast{};
    Account account{};
    Quantity target{}, suggested{};
    Money equity{}, closing_fee_reserve{}, drawdown{};
    std::uint64_t absolute_inventory_ns{};
};
struct Summary final {
    std::uint64_t observations{}, events{}, submits{}, fills{}, turnover{}, cancel_replies{},
        absolute_inventory_ns{}, rejected_intents{};
    Money cash{}, fees{}, equity{}, pnl{}, max_drawdown{}, closing_fee_reserve{}, gross_mid_pnl{},
        spread_cost{};
    Quantity position{}, pending_buy{}, pending_sell{};
    std::uint64_t digest{};
};
[[nodiscard]] PipelineConfig configuration(const learning::Model&, Config);
// One outstanding IOC at most. Outgoing commands and cancellations have the
// same declared delay; ties execute the earlier command first. A full match
// at current touch is a deliberately simplified synthetic venue, not D03.
class Runner final {
    Config config_{};
    PipelineConfig pipeline_{};
    learning::ForecastPublisher publisher_;
    data::FeatureEngine features_;
    std::unique_ptr<SessionEngine> core_;
    std::uint64_t sequence_{}, observations_{}, order_id_{}, fill_id_{}, cancel_replies_{},
        turnover_{}, exposure_{}, rejected_{};
    Time previous_{}, match_due_{}, cancel_due_{};
    std::uint64_t pending_order_{}, pending_cancel_{};
    Money peak_{}, drawdown_{}, spread_cost_{}, mid_cash_{};
    [[nodiscard]] EventOutcome emit(Event);
    void settle(const Observation&);
    void send_cancels(Time);

  public:
    Runner(std::string_view canonical_model, Config);
    [[nodiscard]] Row step(Observation);
    [[nodiscard]] Summary summary(const Row&) const;
    [[nodiscard]] const SessionEngine& core() const noexcept {
        return *core_;
    }
};
} // namespace research::economic
