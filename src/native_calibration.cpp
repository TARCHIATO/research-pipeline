#include "research/native_calibration.hpp"
#include <cmath>
#include <limits>
namespace research::native_calibration {
void Collector::Sum::add(double x) noexcept {
    const auto adjusted = x - correction;
    const auto next = value + adjusted;
    correction = (next - value) - adjusted;
    value = next;
}
Collector::Collector(Time epoch) noexcept : epoch_(epoch) {
    if (epoch.value < 1000000000 ||
        epoch.value > static_cast<std::uint64_t>(INT64_MAX) -
                          native_scenario::total * native_scenario::cadence - 205)
        status_ = Status::invalid;
}
Status Collector::observe(const native_scenario::Quote& q, const Prediction* p) noexcept {
    if (status_ != Status::ok)
        return status_;
    auto fail = [&](Status s) {
        status_ = s;
        return s;
    };
    if (!native_scenario::valid(q) || q.tick != next_ ||
        q.event.value !=
            epoch_.value + static_cast<std::uint64_t>(next_) * native_scenario::cadence)
        return fail(Status::gap);
    if (p &&
        (q.segment != native_scenario::Segment::score || !std::isfinite(p->mean) ||
         !std::isfinite(p->variance) || p->variance < 0 || !std::isfinite(p->q10) ||
         !std::isfinite(p->q50) || !std::isfinite(p->q90) || p->q10 > p->q50 || p->q50 > p->q90))
        return fail(Status::invalid);
    const auto mid2 = q.bid + q.ask;
    if (q.tick >= 1100) {
        auto& old = pending_[(q.tick - 1100) % pending_.size()];
        if (old.active && old.tick == q.tick - 1100) {
            if (!old.entered)
                return fail(Status::wrong_state);
            const auto y = static_cast<double>(mid2 - old.entry_mid2) * 10000.0 /
                           (2.0 * static_cast<double>(money_scale));
            if (!std::isfinite(y * y))
                return fail(Status::invalid);
            all_zero_.add(y * y);
            ++counts_.mature;
            if (old.supported) {
                const auto& f = old.prediction;
                const auto error = f.mean - y;
                const auto pin = [](double actual, double predicted, double tau) {
                    const auto d = actual - predicted;
                    return d >= 0 ? tau * d : (tau - 1) * d;
                };
                if (!std::isfinite(error * error) || !std::isfinite(pin(y, f.q10, .1)) ||
                    !std::isfinite(pin(y, f.q90, .9)))
                    return fail(Status::invalid);
                ++counts_.supported;
                supported_zero_.add(y * y);
                bias_.add(error);
                mse_.add(error * error);
                variance_.add(f.variance);
                q10_.add(pin(y, f.q10, .1));
                q50_.add(pin(y, f.q50, .5));
                q90_.add(pin(y, f.q90, .9));
                if (f.q10 <= y && y <= f.q90)
                    ++counts_.inside80;
            }
            old.active = false;
        }
    }
    if (q.tick >= 100) {
        auto& old = pending_[(q.tick - 100) % pending_.size()];
        if (old.active && old.tick == q.tick - 100) {
            old.entry_mid2 = mid2;
            old.entered = true;
        }
    }
    if (q.segment == native_scenario::Segment::score) {
        ++counts_.requested;
        if (p)
            ++counts_.available;
        const auto score = q.tick - native_scenario::warmup;
        if (score < 8900) {
            auto& slot = pending_[q.tick % pending_.size()];
            if (slot.active)
                return fail(Status::capacity);
            slot = {q.tick, true, false, p != nullptr, 0, p ? *p : Prediction{}};
        } else
            ++counts_.unmature;
    }
    ++next_;
    return Status::ok;
}
Metrics Collector::finish() const noexcept {
    auto out = counts_;
    out.quotes = next_;
    out.status = status_;
    if (out.status == Status::ok && (next_ != native_scenario::total || out.requested != 10000 ||
                                     out.mature != 8900 || out.unmature != 1100))
        out.status = Status::gap;
    if (out.mature)
        out.zero_mse_all = all_zero_.value / static_cast<double>(out.mature);
    if (out.supported) {
        const auto n = static_cast<double>(out.supported);
        out.zero_mse_supported = supported_zero_.value / n;
        out.bias = bias_.value / n;
        out.mse = mse_.value / n;
        out.variance = variance_.value / n;
        out.pinball10 = q10_.value / n;
        out.pinball50 = q50_.value / n;
        out.pinball90 = q90_.value / n;
    }
    for (auto x : {out.zero_mse_all, out.zero_mse_supported, out.bias, out.mse, out.variance,
                   out.pinball10, out.pinball50, out.pinball90})
        if (!std::isfinite(x))
            out.status = Status::invalid;
    out.defined = out.status == Status::ok && out.supported > 0;
    return out;
}
} // namespace research::native_calibration
