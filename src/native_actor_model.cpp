#include "research/native_actor.hpp"
namespace research::native_actor {
SourceConfig source_profile(const Config& c) {
    if (c.policy > Policy::learned ||
        (c.limit.value != 2 && c.limit.value != 4 && c.limit.value != 8) ||
        !native_scenario::valid({native_scenario::Family::null, 0, c.epoch}))
        throw std::invalid_argument("native actor config");
    auto source = native_protocol::profile();
    const Time begin{
        c.epoch.value +
        static_cast<std::uint64_t>(native_scenario::warmup) * native_scenario::cadence + 205};
    const Time end{c.epoch.value +
                   static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence +
                   205};
    if (!native_financing::valid_binding(c.financing, source.account.identity,
                                         source.account.accounting.cash_source, begin, end) ||
        (c.financing.enabled && c.financing.interval.value % native_scenario::cadence != 0))
        throw std::invalid_argument("actor financing config");
    source.account.target.limit = c.limit;
    if (c.liquidate)
        source.account.closeout = {
            true,
            {c.epoch.value +
             static_cast<std::uint64_t>(native_scenario::warmup + native_scenario::score) *
                 native_scenario::cadence +
             205},
            {c.epoch.value +
             static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence + 205}};
    if (c.policy != Policy::learned) {
        if (native_forecast::validate(c.forecast, source.account) != Status::ok)
            throw std::invalid_argument("model supplied to legacy actor policy");
        return source;
    }
    if (!c.forecast.enabled || !c.forecast.model_size ||
        c.forecast.model_size > c.forecast.model.size())
        throw std::invalid_argument("learned actor requires canonical model");
    const auto decoded = learning::decode_model(c.forecast.artifact());
    if (!decoded)
        throw std::invalid_argument("learned actor invalid model");
    const auto& model = decoded.value.config;
    const auto& a = source.account;
    if (model.instrument != a.identity.instrument || model.tick != source.native.bridge.tick_size ||
        model.labels.latency != a.order_latency || model.labels.horizon != a.forecast.horizon ||
        model.labels.max_wait.value || model.labels.max_quote_gap.value != 2000000 ||
        model.labels.fee_per_side.value != a.fee_per_asset.value ||
        model.available.value >= c.epoch.value - 1000)
        throw std::invalid_argument("learned actor incompatible model binding");
    source.forecast = c.forecast;
    source.account.published_forecast = {true,
                                         false,
                                         81,
                                         model.version,
                                         128,
                                         provenance::sha256(c.forecast.artifact()),
                                         model.available,
                                         a.order_latency,
                                         model.tick,
                                         true};
    if (native_forecast::validate(source.forecast, source.account) != Status::ok)
        throw std::invalid_argument("learned actor invalid native publication");
    return source;
}
bool valid(const Config& c) noexcept {
    try {
        (void)source_profile(c);
        return true;
    } catch (...) {
        return false;
    }
}
} // namespace research::native_actor
