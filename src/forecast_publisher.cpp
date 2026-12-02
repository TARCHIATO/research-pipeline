#include "research/forecast_publisher.hpp"
#include "research/sha256.hpp"
#include <algorithm>
namespace research::learning {
ForecastPublisher::ForecastPublisher(std::string_view bytes, PipelineConfig c) : config_(c) {
    const auto m = decode_model(bytes);
    if (!m || !c.published_forecast.enabled || c.tracking.mode != Mode::directional ||
        (c.native_control.required != c.published_forecast.native_enabled) ||
        c.published_forecast.source == 0 ||
        provenance::sha256(bytes) != c.published_forecast.model_sha256)
        return;
    const auto& p = c.published_forecast;
    const auto& t = m.value.config;
    if (t.instrument != c.identity.instrument || t.version != p.model_version ||
        t.available != p.model_available || t.tick != p.tick || t.labels.latency != p.latency ||
        t.labels.horizon != c.forecast.horizon || p.latency != c.order_latency ||
        c.forecast.ttl.value == 0 || p.minimum_support == 0)
        return;
    model_ = m.value;
    ready_ = true;
}
PublishedForecast ForecastPublisher::publish(const data::FeatureState& f, Time now,
                                             std::uint64_t event) const noexcept {
    PublishedForecast out{};
    const auto& c = config_.published_forecast;
    out.source = c.source;
    out.model_sha256 = c.model_sha256;
    out.model_version = c.model_version;
    out.based_on_event = event;
    out.basis = f.quote.stamp;
    out.available = now;
    out.valid_until = now; // absent forecasts never extend validity
    out.latency = c.latency;
    out.horizon = config_.forecast.horizon;
    if (!ready_) {
        out.reason = Status::incompatible;
        return out;
    }
    auto prediction = predict(model_, f, now);
    if (prediction && prediction.value.support < c.minimum_support)
        prediction.status = Status::unavailable;
    if (!prediction) {
        out.reason = prediction.status;
        // Only a valid, fresh feature vector rejected for numerical support
        // can use the explicit zero-mean policy reference. Never hide a gap,
        // future timestamp, wrong grid or stale input behind a fallback.
        if (prediction.status != Status::unavailable || !c.allow_zero_reference ||
            f.status != Status::ok || !data::feature_vector(f))
            return out;
        out.origin = ForecastOrigin::zero_reference;
        out.residual_second_moment = config_.forecast.variance; // configured proxy
    } else {
        const auto& p = prediction.value;
        out.origin = ForecastOrigin::learned;
        out.reason = Status::ok;
        out.mean = p.mean;
        out.residual_second_moment = p.variance;
        out.q10 = p.q10;
        out.q50 = p.q50;
        out.q90 = p.q90;
        out.support = p.support;
        out.pooled = p.pooled;
    }
    const auto expiry = advance(f.quote.stamp.available, config_.forecast.ttl);
    if (!expiry || now.value > expiry.value.value) {
        out.origin = ForecastOrigin::absent;
        out.reason = expiry ? Status::stale : expiry.status;
        out.mean = out.residual_second_moment = out.q10 = out.q50 = out.q90 = 0;
        out.support = 0;
        out.pooled = false;
        return out;
    }
    out.valid_until = {std::min(expiry.value.value, f.valid_until.value)};
    return out;
}
} // namespace research::learning
