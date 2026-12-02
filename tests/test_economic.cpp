#include "research/economic_study.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
using namespace research;
using namespace research::economic;
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
learning::Model model(Duration latency = {200000},
                      study::Family family = study::Family::persistent_signal) {
    std::vector<data::LabelRow> rows;
    for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
        auto t = trajectory(family, study::train_seeds[i], study::Cohort::train, i, 1024, {1000000},
                            latency);
        rows.insert(rows.end(), t.rows.begin(), t.rows.end());
    }
    auto m = learning::fit(rows, training_config({1000000}, latency));
    CHECK(m);
    return m.value;
}
std::vector<Row> run(const learning::Model& m, Config c, std::uint64_t seed = 45569) {
    auto t = trajectory(study::Family::persistent_signal, seed, study::Cohort::validation, 0,
                        c.points, c.horizon, c.latency);
    Runner runner(learning::encode_model(m), c);
    std::vector<Row> rows;
    for (auto q : t.quotes)
        rows.push_back(runner.step(q));
    auto result = runner.summary(rows.back());
    CHECK(result.fills == result.submits);
    CHECK(result.pending_buy.value == 0 && result.pending_sell.value == 0);
    CHECK(result.pnl.value == result.gross_mid_pnl.value - result.spread_cost.value -
                                  result.fees.value - result.closing_fee_reserve.value);
    return rows;
}
void flow() {
    auto m = model();
    auto rows = run(m, {{200000}, {1000000}, {10}, Policy::learned, 256});
    CHECK(rows.back().fills > 0);
    CHECK(rows.back().cancel_replies > 0);
    for (const auto& r : rows) {
        CHECK(r.forecast.origin == ForecastOrigin::learned);
        CHECK(r.forecast.pooled);
        CHECK(r.forecast.residual_second_moment == m.global.variance);
        CHECK(std::abs(r.account.position.value) <= 4);
    }
}
void zero() {
    auto m = model();
    auto rows = run(m, {{200000}, {1000000}, {300}, Policy::zero_reference, 128});
    for (const auto& r : rows) {
        CHECK(r.forecast.origin == ForecastOrigin::zero_reference);
        CHECK(r.forecast.mean == 0);
        CHECK(r.forecast.residual_second_moment == m.global.variance);
        CHECK(r.target.value == 0);
        CHECK(r.fills == 0);
        CHECK(r.equity.value == 1000 * money_scale);
    }
}
void causal() {
    auto m = model();
    auto t = trajectory(study::Family::persistent_signal, 45569, study::Cohort::validation, 0, 128,
                        {1000000}, {200000});
    Runner a(learning::encode_model(m), {{200000}, {1000000}, {10}, Policy::learned, 128});
    Runner b(learning::encode_model(m), {{200000}, {1000000}, {10}, Policy::learned, 128});
    for (std::size_t i = 0; i < t.quotes.size(); ++i) {
        auto q = t.quotes[i];
        auto x = a.step(q);
        if (i >= 64) {
            q.bid.value += 1000;
            q.ask.value += 1000;
        }
        auto y = b.step(q);
        if (i < 64)
            CHECK(x.digest == y.digest);
    }
}
void costs() {
    auto m = model();
    for (auto fee : fees) {
        auto rows = run(m, {{200000}, {1000000}, fee, Policy::learned, 256});
        std::int64_t last_pos{}, cash = 1000 * money_scale, paid{};
        for (const auto& r : rows) {
            const auto change = r.account.position.value - last_pos;
            const auto quantity = std::abs(change);
            paid += quantity * fee.value;
            cash -= change * (change >= 0 ? r.quote.ask.value : r.quote.bid.value) +
                    quantity * fee.value;
            CHECK(r.account.cash.value == cash);
            CHECK(r.account.fees.value == paid);
            CHECK(r.closing_fee_reserve.value == std::abs(r.account.position.value) * fee.value);
            last_pos = r.account.position.value;
        }
    }
}
void latency() {
    for (auto l : latencies) {
        auto m = model(l);
        auto rows = run(m, {l, {1000000}, {10}, Policy::learned, 128});
        std::uint64_t submitted{}, filled{}, origin{};
        for (const auto& r : rows) {
            if (r.fills > filled) {
                CHECK(r.quote.stamp.available.value >= origin + l.value);
                CHECK(r.quote.stamp.available.value - 100000 < origin + l.value);
                filled = r.fills;
            }
            if (r.submits > submitted) {
                origin = r.quote.stamp.available.value + 10;
                submitted = r.submits;
            }
        }
    }
}
void accounting() {
    auto m = model();
    auto rows = run(m, {{200000}, {1000000}, {100}, Policy::learned, 512});
    std::int64_t peak = 1000 * money_scale, drawdown{};
    std::uint64_t exposure{};
    std::int64_t pos{};
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (i)
            exposure += static_cast<std::uint64_t>(std::abs(pos)) *
                        (r.quote.stamp.available.value - rows[i - 1].quote.stamp.available.value);
        pos = r.account.position.value;
        const auto equity = r.account.cash.value +
                            pos * (pos >= 0 ? r.quote.bid.value : r.quote.ask.value) -
                            std::abs(pos) * 100;
        peak = std::max(peak, equity);
        drawdown = std::max(drawdown, peak - equity);
        CHECK(r.equity.value == equity);
        CHECK(r.drawdown.value == drawdown);
        CHECK(r.absolute_inventory_ns == exposure);
    }
}
void guards() {
    auto m = model();
    auto artifact = learning::encode_model(m);
    unsigned refused{};
    for (unsigned k = 0; k < 5; ++k) {
        auto c = Config{};
        if (k == 0)
            c.latency = {100000};
        if (k == 1)
            c.horizon = {500000};
        if (k == 2)
            c.points = 0;
        if (k == 3)
            c.fee_per_asset = {-1};
        if (k == 4)
            c.policy = static_cast<Policy>(255);
        try {
            Runner r(artifact, c);
        } catch (const std::invalid_argument&) {
            ++refused;
        }
    }
    CHECK(refused == 5);
    Runner r(artifact, {});
    auto t = trajectory(study::Family::persistent_signal, 45569, study::Cohort::validation, 0, 2048,
                        {1000000}, {200000});
    (void)r.step(t.quotes[0]);
    bool duplicate = false;
    try {
        (void)r.step(t.quotes[0]);
    } catch (const std::invalid_argument&) {
        duplicate = true;
    }
    CHECK(duplicate);
    const auto sequence = r.core().sequence();
    for (unsigned k = 0; k < 6; ++k) {
        auto q = t.quotes[1];
        if (k == 0)
            q.stamp.quality = Quality::invalid;
        if (k == 1)
            q.bid.value = -1;
        if (k == 2)
            q.ask.value = INT64_MAX;
        if (k == 3)
            q.stamp.available.value += 1;
        if (k == 4)
            q.ask_size.value = 0;
        if (k == 5)
            q.ask.value += 1;
        bool invalid = false;
        try {
            (void)r.step(q);
        } catch (const std::invalid_argument&) {
            invalid = true;
        }
        CHECK(invalid);
        CHECK(r.core().sequence() == sequence);
    }
    (void)r.step(t.quotes[1]);
    auto c = configuration(m, {});
    CHECK(c.capital.enabled);
    CHECK(c.target.risk_aversion == 200);
    CHECK(c.forecast.variance == m.global.variance);
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::string g = argc > 1 ? argv[1] : "";
        if (g == "flow")
            flow();
        else if (g == "zero")
            zero();
        else if (g == "causal")
            causal();
        else if (g == "costs")
            costs();
        else if (g == "latency")
            latency();
        else if (g == "accounting")
            accounting();
        else if (g == "guards")
            guards();
        else
            return 2;
        std::cout << checks << " checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
