#pragma once
#include "research/risk_path.hpp"
#include "shock_fixture.hpp"
namespace research::qualification {
struct PathCase final {
    std::uint64_t id{};
    std::int64_t reference{2}, sign{1};
    unsigned family{};
    std::uint64_t latency{2}, model_delay{};
    int drift{1};
};
inline constexpr std::uint64_t path_case_count = 384;
template <class F> void for_each_path(F&& f) {
    std::uint64_t id{};
    for (auto q : {1, 2, 4, 8})
        for (auto sign : {-1, 1})
            for (unsigned family = 0; family < 6; ++family)
                for (auto latency : {2ULL, 5ULL})
                    for (auto delay : {0ULL, 7ULL})
                        for (auto drift : {-1, 1})
                            f(PathCase{++id, q, sign, family, latency, delay, drift});
}
struct PathFixture final {
    ScheduleFixture seed;
    risk_path::Config config{};
    std::array<risk_path::Node, 8> nodes{};
    std::size_t count{};
    explicit PathFixture(const PathCase& c = {}) : seed(c.reference * c.sign, 100) {
        ShockCase shock{};
        shock.reference = c.reference;
        shock.sign = c.sign;
        shock.announced_volume = 1000;
        shock.latency = c.latency;
        config.calibration = prepare_shock(seed, shock);
        config.sign = static_cast<int>(c.sign);
        config.end = {400};
        auto quote = seed.input.observation;
        auto inputs = seed.input.inputs;
        std::uint64_t seq = quote.stamp.sequence;
        const auto add = [&](std::uint64_t t, std::int64_t move, std::int64_t half,
                             std::int64_t sigma, std::int64_t volume, std::int64_t venue,
                             bool publish) {
            const auto price = 100000000 - c.sign * move;
            if (quote.bid.value != price - half || quote.ask.value != price + half || t == 120) {
                quote.stamp.sequence = ++seq;
                quote.stamp.exchange = quote.stamp.available = {t};
                quote.bid = {price - half};
                quote.ask = {price + half};
            }
            if (publish) {
                inputs.basis = quote.stamp;
                inputs.available = {t};
                inputs.valid_until = {1000000};
                inputs.sigma_h = {sigma};
                inputs.market_volume = {volume};
                inputs.liquidation_cost = {half + 100};
                ++inputs.version;
            }
            nodes[count++] = {{t}, quote, inputs, {venue}};
        };
        add(120, 0, 10, 1000000, 1000, 1000, true);
        const auto sigma = c.family == 3 ? 500000 : 4000000;
        const auto volume = c.family == 2 ? 10 : 80;
        const auto half = c.family == 4 ? 100000 : 10;
        const auto venue = (c.family == 1 || c.family == 5) ? 0 : c.family == 2 ? 10 : 80;
        add(140, 1000000, half, sigma, volume, venue, c.model_delay == 0);
        if (c.model_delay)
            add(140 + c.model_delay, 1000000, half, sigma, volume, venue, true);
        add(160, 1000000 + c.drift * 1000000, half, sigma, volume, venue, true);
        add(180, 1000000 + c.drift * 2000000, half, sigma, volume, c.family == 3 ? 0 : venue, true);
        add(220, 1000000 + c.drift * 2000000, half, sigma, volume, c.family == 1 ? 0 : 80, true);
        add(240, 1000000 + c.drift * 2000000, 10, 1000000, 80, c.family == 1 ? 0 : 80, true);
        add(260, 1000000 + c.drift * 2000000, 10, 1000000, 80, c.family == 1 ? 0 : 80, true);
    }
    std::span<const risk_path::Node> path() const {
        return {nodes.data(), count};
    }
};
} // namespace research::qualification
