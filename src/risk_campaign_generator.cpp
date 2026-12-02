#include "research/risk_campaign.hpp"
#include <algorithm>
#include <charconv>
namespace research::risk_campaign {
namespace {
struct Random {
    std::uint64_t state;
    std::uint64_t next() noexcept {
        auto z = (state += UINT64_C(0x9e3779b97f4a7c15));
        z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
        z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
        return z ^ (z >> 31);
    }
    std::int64_t pick(std::int64_t n) noexcept {
        return static_cast<std::int64_t>(next() % static_cast<std::uint64_t>(n));
    }
};
} // namespace
Result<Path> generate(const Case& c, const Observation& initial,
                      const risk_budget::Inputs& initial_inputs) noexcept {
    if (!c.seed || !c.id || (c.reference != 2 && c.reference != 8) ||
        (c.sign != -1 && c.sign != 1) || c.family >= 6 || (c.latency != 2 && c.latency != 5))
        return {{}, Status::invalid};
    Random r{c.seed ^ UINT64_C(0xc020050000000001) ^
             (static_cast<std::uint64_t>(c.reference) << 48) ^
             (c.sign < 0 ? UINT64_C(0x8000000000000000) : 0) ^
             (static_cast<std::uint64_t>(c.family) * UINT64_C(0xd1342543de82ef95)) ^ c.latency};
    const auto calm = 112 + r.pick(7), shock = 136 + r.pick(9),
               delay =
                   std::array<std::int64_t, 4>{0, 3, 7, 11}[static_cast<std::size_t>(r.pick(4))];
    const auto gap = 400000 + r.pick(1600001), d1 = -750000 + r.pick(2000001),
               d2 = -1500000 + r.pick(3000001);
    const auto sigma =
        c.family == 3 ? std::array<std::int64_t, 4>{250000, 400000, 600000,
                                                    800000}[static_cast<std::size_t>(r.pick(4))]
                      : std::array<std::int64_t, 4>{2000000, 3000000, 5000000,
                                                    7000000}[static_cast<std::size_t>(r.pick(4))];
    const auto volume =
        c.family == 2
            ? std::array<std::int64_t, 3>{10, 20, 30}[static_cast<std::size_t>(r.pick(3))]
            : std::array<std::int64_t, 3>{40, 80, 120}[static_cast<std::size_t>(r.pick(3))];
    const auto half =
        c.family == 4
            ? 50000 + r.pick(100001)
            : std::array<std::int64_t, 3>{10, 25, 100}[static_cast<std::size_t>(r.pick(3))];
    const auto second = 162 + r.pick(7), third = 184 + r.pick(7), recovery = 220 + r.pick(11),
               normal = 250 + r.pick(7), flat = 280 + r.pick(9), end = 500 + r.pick(40);
    const auto venue = (c.family == 1 || c.family == 5) ? 0 : c.family == 0 ? volume / 2 : volume;
    Path out{};
    out.end = {static_cast<std::uint64_t>(end)};
    auto quote = initial;
    auto inputs = initial_inputs;
    auto seq = quote.stamp.sequence;
    const auto add = [&](std::int64_t t, std::int64_t move, std::int64_t spread, std::int64_t sig,
                         std::int64_t vol, std::int64_t real, bool publish) {
        const auto price = 100000000 - c.sign * move;
        if (quote.bid.value != price - spread || quote.ask.value != price + spread || t == calm) {
            quote.stamp.sequence = ++seq;
            quote.stamp.exchange = quote.stamp.available = {static_cast<std::uint64_t>(t)};
            quote.bid = {price - spread};
            quote.ask = {price + spread};
        }
        if (publish) {
            inputs.basis = quote.stamp;
            inputs.available = {static_cast<std::uint64_t>(t)};
            inputs.valid_until = {1000000};
            inputs.sigma_h = {sig};
            inputs.market_volume = {vol};
            inputs.liquidation_cost = {spread + 100};
            ++inputs.version;
        }
        out.nodes[out.count++] = {{static_cast<std::uint64_t>(t)}, quote, inputs, {real}};
    };
    add(calm, 0, 10, 1000000, 1000, 1000, true);
    add(shock, gap, half, sigma, volume, venue, delay == 0);
    if (delay)
        add(shock + delay, gap, half, sigma, volume, venue, true);
    add(second, gap + d1, half, sigma, volume, venue, true);
    add(third, gap + d2, half, sigma, volume, c.family == 3 ? 0 : venue, true);
    add(recovery, gap + d2, half, sigma, volume, c.family == 1 ? 0 : 80, true);
    add(normal, gap + d2, 10, 1000000, 80, c.family == 1 ? 0 : 80, true);
    add(flat, gap + d2, 10, 1000000, 80, c.family == 1 ? 0 : 80, true);
    return {out, Status::ok};
}
std::string encode_seeds(const Seeds& seeds) {
    std::string out = "RPSHOCKSEEDS001\n";
    for (std::size_t i = 0; i < seeds.size(); ++i) {
        if (!seeds[i] || std::find(seeds.begin(), seeds.begin() + static_cast<std::ptrdiff_t>(i),
                                   seeds[i]) != seeds.begin() + static_cast<std::ptrdiff_t>(i))
            return {};
        out += std::to_string(seeds[i]) + '\n';
    }
    return out;
}
Result<Seeds> decode_seeds(std::string_view text) {
    const auto original = text;
    constexpr std::string_view magic = "RPSHOCKSEEDS001\n";
    if (!text.starts_with(magic))
        return {};
    text.remove_prefix(magic.size());
    Seeds out{};
    for (auto& n : out) {
        const auto end = text.find('\n');
        if (end == text.npos)
            return {};
        const auto token = text.substr(0, end);
        const auto p = std::from_chars(token.data(), token.data() + token.size(), n);
        if (p.ec != std::errc{} || p.ptr != token.data() + token.size())
            return {};
        text.remove_prefix(end + 1);
    }
    if (!text.empty() || encode_seeds(out) != original)
        return {};
    return {out, Status::ok};
}
std::string protocol() {
    return "RPSHOCKPROTOCOL001\n"
           "domain synthetic mono_instrument directional step1 one_unit_child no_cancellation "
           "no_native\n"
           "runtime risk_path_v1 seed_ledger_cash2000000000 fee100 sigma_initial1000000 "
           "horizon_liquidation10 burst1 terminal99 asof100\n"
           "engine_reference_source "
           "93533a556eee4bfc80ef30c1e6739377e7251eca363cac7899f996090968c01c\n"
           "generator splitmix64_modulo_v1 "
           "seed_xor_c020050000000001_refshift48_signbit_family_d1342543de82ef95_latency\n"
           "seed_count 16 cases_per_seed48 references2_8 signs_minus_plus families0_5 "
           "latencies2_5\n"
           "draw_order calm7 shock9 delay4 gap1600001 d1_2000001 d2_3000001 sigma4 volume3 "
           "spread_conditional second7 third7 recovery11 normal7 flat9 end40\n"
           "ranges calm112_118 shock136_144 delay0_3_7_11 gap400000_2000000 d1_minus750000_1250000 "
           "d2_minus1500000_1500000 sigma_hi2m_3m_5m_7m sigma_low250k_400k_600k_800k "
           "volume_low10_20_30_volume_other40_80_120 halfwide50000_150000_halfother10_25_100 "
           "second162_168 third184_190 recovery220_230 normal250_256 flat280_288 cutoff500_539\n"
           "families sigma_jump persistent_zero_venue known_low_volume low_sigma_temporary_freeze "
           "wide_spread temporary_zero_venue\n"
           "policies constant_size constant_volatility_risk liquidity_aware all_shared_hard_gates\n"
           "risk_match exact_same_initial_quantity_sigma_capital_cash_each_case no_posthoc_gain\n"
           "primary paired_delta_known_C02_excess_quantity_ns versus_constant all_cases\n"
           "secondary paired_MDD_cost_exposure_risk_breach_time_censoring_unavailable\n"
           "flat_time only_both_complete otherwise_undefined never_zero_imputation\n"
           "selection none no_policy_tuning no_market_probability no_pvalues "
           "no_Sharpe_confirmation\n"
           "censoring_report_all committed_orders_survive_model_changes\n"
           "comparison output_both_candidate_policies not_only_winner "
           "crisis_correlations_not_covered\n"
           "opening exclusive_marker_before_generation failures_consume_no_retry "
           "replay_consumed_only\n";
}
} // namespace research::risk_campaign
