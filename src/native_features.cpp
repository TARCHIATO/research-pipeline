#include "research/native_features.hpp"
namespace research::native_features {
void Stream::invalidate() noexcept {
    engine_.invalidate();
    state_.features = {};
    state_.snapshot_required = true;
    state_.first = false;
    state_.feature_reset = false;
    ++state_.barriers;
}
void Stream::snapshot() noexcept {
    invalidate();
    state_.snapshot_required = false;
    state_.first = true;
}
Observation Stream::adapt(Observation q) const noexcept {
    q.stamp.full_snapshot = !state_.snapshot_required && state_.first;
    return q;
}
void Stream::observe(const Observation& q, Time now) noexcept {
    ++state_.observations;
    const auto causal = adapt(q);
    const bool reset = causal.stamp.full_snapshot;
    const auto f = engine_.observe(causal, now);
    if (state_.snapshot_required || !f) {
        const auto reason = state_.snapshot_required ? Status::unavailable : f.status;
        invalidate();
        state_.features.quote = q;
        state_.features.computed = now;
        state_.features.status = reason;
    } else {
        state_.features = f.value;
        state_.features.quote = q;
        state_.feature_reset = reset;
        state_.first = false;
    }
}
data::FeatureState Stream::canonical() const noexcept {
    auto f = state_.features;
    f.quote.stamp.full_snapshot = state_.feature_reset;
    if (f.status != Status::ok)
        f.quote.stamp.quality = Quality::invalid;
    return f;
}
} // namespace research::native_features
