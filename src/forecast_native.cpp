#include "research/forecast_native.hpp"
#include <algorithm>
#include <stdexcept>
namespace research::native_forecast {
Status validate(const Config& c, const PipelineConfig& p) noexcept {
    if (!c.enabled)
        return !p.published_forecast.enabled && !p.published_forecast.native_enabled &&
                       c.model_size == 0 &&
                       std::all_of(c.model.begin(), c.model.end(), [](char v) { return v == 0; })
                   ? Status::ok
                   : Status::unsupported;
    if (!p.published_forecast.native_enabled || !p.published_forecast.enabled ||
        !p.native_control.required || c.model_size == 0 || c.model_size > c.model.size() ||
        !std::all_of(c.model.begin() + c.model_size, c.model.end(), [](char v) { return v == 0; }))
        return Status::invalid;
    try {
        return learning::ForecastPublisher(c.artifact(), p).ready() ? Status::ok
                                                                    : Status::incompatible;
    } catch (...) {
        return Status::invalid;
    }
}
Producer::Producer(const Config& c, const PipelineConfig& p)
    : features_({p.published_forecast.tick, p.forecast.ttl}), publisher_(c.artifact(), p) {
    if (!c.enabled || validate(c, p) != Status::ok)
        throw std::invalid_argument("Invalid native Forecast producer");
}
void Producer::sync() noexcept {
    const auto& f = features_.state();
    state_.features = f.features;
    state_.observations = f.observations;
    state_.barriers = f.barriers;
    state_.snapshot_required = f.snapshot_required;
    state_.first = f.first;
    state_.feature_reset = f.feature_reset;
}
void Producer::invalidate() noexcept {
    features_.invalidate();
    sync();
    state_.publication = {};
}
void Producer::snapshot() noexcept {
    features_.snapshot();
    sync();
    state_.publication = {};
}
Observation Producer::adapt(Observation q) const noexcept {
    return features_.adapt(q);
}
PublishedForecast Producer::observe(const Observation& q, Time now, std::uint64_t event) noexcept {
    features_.observe(q, now);
    sync();
    state_.publication = publisher_.publish(state_.features, now, event);
    ++state_.publications;
    return state_.publication;
}
} // namespace research::native_forecast
