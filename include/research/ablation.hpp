#pragma once
#include "research/economic.hpp"
#include <filesystem>
#include <string>
#include <vector>
namespace research::ablation {
enum class Family : std::uint8_t { informative, null_price };
enum class MeanCase : std::uint8_t { zero, weak, calibrated, miscalibrated, inverted };
struct Config final {
    Duration latency{200000}, horizon{1000000};
    Money fee_per_asset{100};
    DecisionPolicy selection{};
    MeanCase mean{MeanCase::calibrated};
    std::size_t points{256};
};
using Row = economic::Row;
using Summary = economic::Summary;
[[nodiscard]] PipelineConfig configuration(Config);
[[nodiscard]] std::vector<Observation> market(Family, std::uint64_t, std::size_t);
[[nodiscard]] std::string protocol();
class Runner final {
    Config config_{};
    PipelineConfig pipeline_{};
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
    explicit Runner(Config);
    [[nodiscard]] Row step(Observation);
    [[nodiscard]] Summary summary(const Row&) const;
    [[nodiscard]] const SessionEngine& core() const noexcept {
        return *core_;
    }
};
// Known synthetic families. Validation chooses exposure only, never PnL.
void prepare(const std::filesystem::path&, std::size_t);
void validate(const std::filesystem::path&, std::size_t);
void evaluate(const std::filesystem::path&, std::size_t);
} // namespace research::ablation
