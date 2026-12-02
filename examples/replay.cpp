#include "research/build.hpp"
#include "research/simulation.hpp"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
std::uint64_t number(std::string_view s) {
    std::uint64_t out{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size())
        throw std::invalid_argument("Invalid integer argument");
    return out;
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::filesystem::path output;
        std::uint64_t steps = 2000;
        research::SimulationConfig simulation{};
        research::PipelineConfig config{};
        std::string scenario = "no_alpha", policy = "conservative";
        for (int i = 1; i < argc; ++i) {
            const std::string_view key = argv[i];
            if (i + 1 == argc)
                throw std::invalid_argument("Missing argument value");
            const std::string value = argv[++i];
            if (key == "--output")
                output = value;
            else if (key == "--seed")
                simulation.seed = number(value);
            else if (key == "--steps")
                steps = number(value);
            else if (key == "--scenario")
                scenario = value;
            else if (key == "--policy")
                policy = value;
            else
                throw std::invalid_argument("Unknown argument");
        }
        if (output.empty() || steps == 0 || steps > 100'000)
            throw std::invalid_argument("Require --output DIR and 1..100000 steps");
        if (scenario == "trend")
            simulation.scenario = research::Scenario::trend;
        else if (scenario == "reversal")
            simulation.scenario = research::Scenario::reversal;
        else if (scenario == "gap")
            simulation.scenario = research::Scenario::gap;
        else if (scenario != "no_alpha")
            throw std::invalid_argument("Unknown scenario");
        // 'active' is deliberately an untrained, aggressive test candidate to
        // exercise fills. Its economic losses are kept in the reports.
        if (policy == "active")
            config.forecast.imbalance_coefficient = .05;
        else if (policy != "conservative")
            throw std::invalid_argument("Unknown policy");
        if (std::filesystem::exists(output))
            throw std::invalid_argument("Output directory already exists; choose a new run ID");
        std::filesystem::create_directories(output);
        std::ofstream csv(output / "trace.csv");
        csv.exceptions(std::ios::badbit | std::ios::failbit);
        csv << std::setprecision(17);
        csv << "sequence,available_ns,bid_micro,ask_micro,bid_size,ask_size,decision_id,target,"
               "order_id,order_side,order_qty,fill_id,fill_order_id,fill_qty,fill_price_micro,fill_"
               "fee_micro,canceled_order_id,cash_micro,position,pending_buy,pending_sell,equity_"
               "micro,status,digest,cost_per_asset\n";
        auto pipeline = std::make_unique<research::Pipeline>(config);
        research::SyntheticMarket market(simulation);
        research::Step last{};
        std::uint64_t rejected = 0, orders = 0;
        std::int64_t peak = config.initial_cash.value, mdd = 0;
        for (std::uint64_t i = 0; i < steps; ++i) {
            const auto o = market.next();
            if (!o)
                throw std::runtime_error("Generator rejected trajectory");
            last = pipeline->on_observation(o.value);
            if (pipeline->terminal_fault() != research::Status::ok)
                throw std::runtime_error("Terminal runtime fault");
            if (last.status != research::Status::ok)
                ++rejected;
            if (last.submitted.id != 0)
                ++orders;
            peak = std::max(peak, last.equity.value);
            mdd = std::max(mdd, peak - last.equity.value);
            csv << o.value.stamp.sequence << ',' << o.value.stamp.available.value << ','
                << o.value.bid.value << ',' << o.value.ask.value << ',' << o.value.bid_size.value
                << ',' << o.value.ask_size.value << ',' << last.decision.id << ','
                << last.decision.target.value << ',' << last.submitted.id << ','
                << static_cast<unsigned>(last.submitted.side) << ','
                << last.submitted.quantity.value << ',' << last.fill.id << ',' << last.fill.order_id
                << ',' << last.fill.quantity.value << ',' << last.fill.price.value << ','
                << last.fill.fees.value << ',' << last.canceled_order_id << ','
                << last.account.cash.value << ',' << last.account.position.value << ','
                << last.account.pending_buy.value << ',' << last.account.pending_sell.value << ','
                << last.equity.value << ',' << static_cast<unsigned>(last.status) << ','
                << last.digest << ',' << last.cost_per_asset << '\n';
        }
        csv.close();
        std::ofstream report(output / "report.json");
        report.exceptions(std::ios::badbit | std::ios::failbit);
        report << std::setprecision(17);
        report << "{\n  \"schema\": 1,\n  \"market_data\": false,\n  \"source_hash\": \""
               << research::source_hash << "\",\n  \"compiler\": \"" << research::compiler_id
               << "\",\n  \"build_type\": \"" << research::build_type << "\",\n  \"scenario\": \""
               << scenario << "\",\n  \"policy\": \"" << policy
               << "\",\n  \"seed\": " << simulation.seed << ",\n  \"steps\": " << steps
               << ",\n  \"cadence_ns\": " << simulation.cadence.value
               << ",\n  \"order_latency_ns\": " << config.order_latency.value
               << ",\n  \"initial_cash_micro\": " << config.initial_cash.value
               << ",\n  \"fee_per_asset_micro\": " << config.fee_per_asset.value
               << ",\n  \"forecast_coefficient\": " << config.forecast.imbalance_coefficient
               << ",\n  \"forecast_variance\": " << config.forecast.variance
               << ",\n  \"forecast_ambiguity\": " << config.forecast.ambiguity
               << ",\n  \"forecast_horizon_ns\": " << config.forecast.horizon.value
               << ",\n  \"forecast_ttl_ns\": " << config.forecast.ttl.value
               << ",\n  \"cost_per_asset_floor\": " << config.target.cost_per_asset
               << ",\n  \"cost_model\": \"max(floor, observed_half_spread_plus_fee)\""
               << ",\n  \"risk_aversion\": " << config.target.risk_aversion
               << ",\n  \"target_limit\": " << config.target.limit.value
               << ",\n  \"max_position\": " << config.risk.max_position.value
               << ",\n  \"max_notional_micro\": " << config.risk.max_notional.value
               << ",\n  \"max_top_participation\": " << config.risk.max_top_participation
               << ",\n  \"max_child\": " << config.tracking.max_child.value
               << ",\n  \"degrade_after_ns\": " << config.supervision.degrade_after.value
               << ",\n  \"expire_after_ns\": " << config.supervision.expire_after.value
               << ",\n  \"drawdown_limit_micro\": " << config.drawdown_limit.value
               << ",\n  \"orders\": " << orders << ",\n  \"fills\": " << last.account.fill_count
               << ",\n  \"rejected_observations\": " << rejected
               << ",\n  \"final_cash_micro\": " << last.account.cash.value
               << ",\n  \"final_position\": " << last.account.position.value
               << ",\n  \"pending_buy\": " << last.account.pending_buy.value
               << ",\n  \"pending_sell\": " << last.account.pending_sell.value
               << ",\n  \"liquidation_value_before_exit_fees_micro\": " << last.equity.value
               << ",\n  \"pnl_before_exit_fees_micro\": "
               << last.equity.value - config.initial_cash.value
               << ",\n  \"max_drawdown_micro\": " << mdd << ",\n  \"trace_digest\": " << last.digest
               << "\n}\n";
        report.close();
        std::cout << "Synthetic replay: " << steps << " observations, " << last.account.fill_count
                  << " fills, P&L before exit fees "
                  << static_cast<double>(last.equity.value - config.initial_cash.value) / 1e6
                  << ".\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
