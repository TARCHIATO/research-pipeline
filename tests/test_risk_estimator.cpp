#include "research/risk_estimator.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace research;
namespace re = research::risk_estimator;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
re::Config config() {
    re::Config c{};
    c.window = 4;
    c.minimum_returns = 2;
    c.cadence = {100};
    c.risk_horizon = {400};
    c.liquidation_horizon = {1000};
    c.ttl = {1000};
    c.sigma_floor = {1};
    c.sigma_ceiling = {1000000};
    c.stress_floor = {0};
    c.exit_cost_floor = {0};
    c.volume_ceiling = {1000000};
    return c;
}
Observation quote(unsigned n, std::int64_t mid = 100000000) {
    const Time t{10000 + 100 * static_cast<std::uint64_t>(n)};
    return {{{1, 1, 1}, n + 1, t, t, Quality::valid, true}, {mid - 10}, {mid + 10}, {1000}, {1000}};
}
re::Sample sample(unsigned n, std::int64_t mid = 100000000, std::int64_t volume = 10) {
    auto o = quote(n, mid);
    return {o, {o.stamp.available.value - 100}, {volume}, true};
}
void contract() {
    auto c = config();
    CHECK(re::validate(c) == Status::ok);
    for (unsigned n = 0; n < 16; ++n) {
        auto b = c;
        switch (n) {
        case 0:
            b.source = 0;
            break;
        case 1:
            b.version = 0;
            break;
        case 2:
            b.window = 257;
            break;
        case 3:
            b.minimum_returns = 1;
            break;
        case 4:
            b.minimum_returns = 5;
            break;
        case 5:
            b.cadence = {0};
            break;
        case 6:
            b.sigma_floor = {0};
            break;
        case 7:
            b.sigma_ceiling = {0};
            break;
        case 8:
            b.volume_floor = {-1};
            break;
        case 9:
            b.volume_ceiling = {max_policy_quantity + 1};
            break;
        case 10:
            b.volume_haircut_ppm = 1000001;
            break;
        case 11:
            b.declared_volume = {1};
            break;
        case 12:
            b.stress_multiplier_ppm = 999999;
            break;
        case 13:
            b.fee_per_asset = {-1};
            break;
        case 14:
            b.volume_mode = static_cast<re::VolumeMode>(255);
            break;
        default:
            b.cadence = {UINT64_MAX};
            break;
        }
        CHECK(re::validate(b) == Status::invalid && !re::encode(b));
        re::Estimator e(b);
        CHECK(e.read({10000}).status == Status::invalid);
    }
}
void codec() {
    auto c = config();
    auto b = re::encode(c);
    CHECK(b && b.value.size() == 161);
    auto d = re::decode(b.value);
    CHECK(d && d.value == c);
    for (std::size_t n = 0; n < b.value.size(); ++n)
        CHECK(!re::decode({b.value.data(), n}));
    for (unsigned n = 0; n < 12; ++n) {
        auto bad = b.value;
        bad[n] ^= std::byte{255};
        CHECK(!re::decode(bad));
    }
    std::array<std::byte, 162> extra{};
    CHECK(!re::decode(extra));
    c.volume_mode = re::VolumeMode::declared_scenario;
    c.declared_volume = {INT64_MAX};
    c.source = c.version = UINT64_MAX;
    CHECK(re::decode(re::encode(c).value).value == c);
}
void volatility() {
    re::Estimator e(config());
    CHECK(e.restart(quote(0), {10000}) == Status::ok);
    CHECK(e.read({10000}).reason == re::Reason::warming);
    for (unsigned n = 1; n < 12; ++n) {
        auto s = sample(n, 100000000 + static_cast<std::int64_t>(n) * 100);
        CHECK(e.push(s, s.quote.stamp.available) == Status::ok);
        auto r = e.read(s.quote.stamp.available);
        CHECK(r.returns == std::min(n, 4U));
        CHECK(r.begin.value == 10000 + (n - r.returns) * 100);
        if (n >= 2) {
            CHECK(r.status == Status::ok && r.raw_sigma.value == 200 &&
                  r.inputs.sigma_h.value == 200);
        } else
            CHECK(r.status == Status::unavailable && r.inputs.source == 0);
    }
    auto c = config();
    c.sigma_floor = {100};
    c.sigma_ceiling = {200};
    re::Estimator flat(c);
    CHECK(flat.restart(quote(0), {10000}) == Status::ok);
    for (unsigned n = 1; n <= 2; ++n)
        CHECK(flat.push(sample(n), quote(n).stamp.available) == Status::ok);
    auto r = flat.read({10200});
    CHECK(r.status == Status::ok && r.raw_sigma.value == 0 && r.inputs.sigma_h.value == 100 &&
          (r.flags & re::sigma_floored));
    CHECK(flat.push(sample(3, 101000000), {10300}) == Status::ok);
    CHECK(flat.read({10300}).reason == re::Reason::sigma_above_ceiling &&
          flat.read({10300}).inputs.source == 0);
    for (unsigned n = 4; n <= 8; ++n)
        CHECK(flat.push(sample(n, 101000000), quote(n).stamp.available) == Status::ok);
    CHECK(flat.read({10800}).status == Status::ok); // shock leaves the fixed window, no retuning
    // Half-micro midpoint changes are squared before division, never truncated away.
    re::Estimator half(config());
    CHECK(half.restart(quote(0), {10000}) == Status::ok);
    auto a = sample(1);
    a.quote.ask.value++;
    CHECK(half.push(a, {10100}) == Status::ok);
    auto b = sample(2);
    CHECK(half.push(b, {10200}) == Status::ok);
    r = half.read({10200});
    CHECK(r.squared_lo == 2 && r.raw_sigma.value == 1);
}
void capacity() {
    for (unsigned mode = 0; mode < 4; ++mode) {
        auto c = config();
        if (mode == 1)
            c.volume_ceiling = {7};
        if (mode == 2)
            c.volume_floor = {60};
        if (mode == 3) {
            c.volume_mode = re::VolumeMode::declared_scenario;
            c.declared_volume = {40};
        }
        re::Estimator e(c);
        CHECK(e.restart(quote(0), {10000}) == Status::ok);
        for (unsigned n = 1; n <= 2; ++n) {
            auto s = sample(n);
            if (mode == 3) {
                s.volume_complete = false;
                s.interval_market_volume = {0};
            }
            CHECK(e.push(s, quote(n).stamp.available) == Status::ok);
        }
        auto r = e.read({10200});
        CHECK(r.status == Status::ok);
        CHECK(r.inputs.market_volume.value == (mode == 0   ? 50
                                               : mode == 1 ? 7
                                               : mode == 2 ? 0
                                                           : 20));
        CHECK(r.raw_volume.value == (mode == 3 ? 40 : 100));
        if (mode == 1)
            CHECK(r.flags & re::volume_capped);
        if (mode == 2)
            CHECK(r.flags & re::volume_below_floor);
        if (mode == 3)
            CHECK(r.inputs.origin == risk_budget::Origin::declared_scenario);
    }
}
void causality() {
    re::Estimator e(config());
    CHECK(e.restart(quote(0), {10000}) == Status::ok);
    auto a = sample(1);
    CHECK(e.push(a, {10100}) == Status::ok);
    auto b = sample(2);
    CHECK(e.push(b, {10200}) == Status::ok);
    CHECK(e.push(b, {10201}) == Status::duplicate);
    auto r = e.read({11200});
    CHECK(r.status == Status::ok && r.inputs.valid_until.value == 11200);
    CHECK(e.read({11201}).status == Status::stale && e.read({10200}).status == Status::future);
    // Independent prefixes give the same evidence and estimates, unaffected by later data.
    re::Estimator left(config()), right(config());
    CHECK(left.restart(quote(0), {10000}) == Status::ok);
    CHECK(right.restart(quote(0), {10000}) == Status::ok);
    for (unsigned n = 1; n < 20; ++n) {
        auto s = sample(n, 100000000 + static_cast<std::int64_t>(n) * 13);
        CHECK(left.push(s, quote(n).stamp.available) == Status::ok);
        CHECK(right.push(s, quote(n).stamp.available) == Status::ok);
        auto l = left.read(quote(n).stamp.available), rr = right.read(quote(n).stamp.available);
        CHECK(l.squared_lo == rr.squared_lo && l.raw_sigma == rr.raw_sigma &&
              l.inputs.market_volume == rr.inputs.market_volume);
    }
    auto latest = left.read({11900});
    CHECK(right.push(sample(20, 103000000), {12000}) == Status::ok);
    CHECK(left.read({11900}).squared_lo == latest.squared_lo);
}
void lifecycle() {
    for (unsigned kind = 0; kind < 7; ++kind) {
        re::Estimator e(config());
        CHECK(e.push(sample(1), {10100}) == Status::wrong_state);
        CHECK(e.restart(quote(0), {10000}) == Status::ok);
        auto s = sample(1);
        if (kind == 0)
            s.quote.stamp.identity.generation = 2;
        if (kind == 1)
            s.quote.stamp.sequence++;
        if (kind == 2)
            s.interval_begin.value++;
        if (kind == 3)
            s.volume_complete = false;
        if (kind == 4)
            s.quote.stamp.quality = Quality::invalid;
        if (kind == 5)
            s.quote.stamp.available.value++;
        if (kind == 6)
            s.interval_market_volume = {-1};
        CHECK(e.push(s, {10101}) != Status::ok);
        CHECK(e.read({10101}).reason == re::Reason::broken_stream);
        CHECK(e.push(sample(1), {10101}) != Status::ok);
        auto fresh = quote(2);
        CHECK(e.restart(fresh, {10200}) == Status::ok);
        CHECK(e.read({10200}).returns == 0);
    }
    re::Estimator e(config());
    auto o = quote(0);
    o.stamp.full_snapshot = false;
    CHECK(e.restart(o, {10000}) == Status::gap);
    CHECK(e.restart(quote(0), {10000}) == Status::ok);
    auto s = sample(1);
    CHECK(e.push(s, {10100}) == Status::ok);
    s.interval_market_volume.value++;
    CHECK(e.push(s, {10100}) == Status::conflict);
    auto c = config();
    c.risk_horizon = {UINT64_MAX};
    re::Estimator huge(c);
    auto initial = quote(0);
    initial.bid = {1};
    initial.ask = {1};
    CHECK(huge.restart(initial, {10000}) == Status::ok);
    auto hi = sample(1);
    hi.quote.bid = hi.quote.ask = {INT64_MAX};
    CHECK(huge.push(hi, {10100}) == Status::ok);
    auto low = sample(2);
    low.quote.bid = low.quote.ask = {1};
    CHECK(huge.push(low, {10200}) == Status::overflow);
    CHECK(huge.read({10200}).status == Status::overflow);
}
void bridge() {
    auto c = config();
    re::Estimator e(c);
    CHECK(e.restart(quote(0), {10000}) == Status::ok);
    for (unsigned n = 1; n <= 2; ++n)
        CHECK(e.push(sample(n), quote(n).stamp.available) == Status::ok);
    auto r = e.read({10200});
    risk_budget::Budget b{};
    b.risk_horizon = c.risk_horizon;
    b.liquidation_horizon = c.liquidation_horizon;
    b.input_ttl = c.ttl;
    Account a{};
    a.cash = {1000 * money_scale};
    auto d = risk_budget::assess(b, a, quote(2), r.inputs, {10200});
    CHECK(r.status == Status::ok && d.status == Status::ok && d.upper.value == 5);
    CHECK(r.inputs.origin == risk_budget::Origin::causal_estimate && r.inputs.source == 28);
    CHECK(risk_budget::assess(b, a, quote(2), e.read({11201}).inputs, {11201}).status !=
          Status::ok);
}
void invariance() {
    for (auto scale : {1LL, 10LL, 1000LL}) {
        auto c = config();
        c.sigma_floor.value *= scale;
        c.sigma_ceiling.value *= scale;
        c.stress_floor.value *= scale;
        c.fee_per_asset.value *= scale;
        c.exit_cost_floor.value *= scale;
        re::Estimator e(c);
        auto first = quote(0);
        first.bid.value *= scale;
        first.ask.value *= scale;
        CHECK(e.restart(first, {10000}) == Status::ok);
        for (unsigned n = 1; n < 20; ++n) {
            auto s = sample(n, 100000000 + static_cast<std::int64_t>(n) * 100);
            s.quote.bid.value *= scale;
            s.quote.ask.value *= scale;
            CHECK(e.push(s, quote(n).stamp.available) == Status::ok);
            if (n >= 2) {
                auto r = e.read(quote(n).stamp.available);
                CHECK(r.status == Status::ok && r.inputs.sigma_h.value == 200 * scale &&
                      r.inputs.liquidation_cost.value == 110 * scale &&
                      r.inputs.market_volume.value == 50);
            }
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc == 2 ? argv[1] : "";
        if (g == "contract")
            contract();
        else if (g == "codec")
            codec();
        else if (g == "volatility")
            volatility();
        else if (g == "capacity")
            capacity();
        else if (g == "causality")
            causality();
        else if (g == "lifecycle")
            lifecycle();
        else if (g == "bridge")
            bridge();
        else if (g == "invariance")
            invariance();
        else
            throw std::invalid_argument("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
