#include "research/features.hpp"
#include <cmath>
#include <limits>

namespace research::data {
bool valid_quote(const Observation& o) noexcept {
    return o.stamp.quality == Quality::valid && o.stamp.identity.session != 0 &&
           o.stamp.identity.generation != 0 && o.stamp.identity.instrument != 0 &&
           o.stamp.sequence != 0 && o.bid.value > 0 && o.ask.value >= o.bid.value &&
           o.bid_size.value >= 0 && o.ask_size.value >= 0;
}
Result<FeatureState> FeatureEngine::observe(const Observation& o, Time now) noexcept {
    const auto fail = [&](Status status) -> Result<FeatureState> {
        ready_ = false;
        return {{}, status};
    };
    if (config_.tick.value <= 0 || config_.ttl.value == 0 || !valid_quote(o) ||
        o.bid.value % config_.tick.value != 0 || o.ask.value % config_.tick.value != 0)
        return fail(Status::invalid);
    if (o.stamp.available.value > now.value)
        return fail(Status::future);
    const auto until = advance(o.stamp.available, config_.ttl);
    if (!until)
        return fail(until.status);
    if (now.value > until.value.value)
        return fail(Status::stale);
    const bool same = o.stamp.identity == state_.quote.stamp.identity;
    if (ready_ && same && o.stamp.sequence == state_.quote.stamp.sequence) {
        if (o == state_.quote)
            return {state_, Status::duplicate};
        return fail(Status::conflict);
    }
    if (ready_ && (now.value < state_.computed.value ||
                   o.stamp.available.value < state_.quote.stamp.available.value))
        return fail(Status::invalid);
    if ((!ready_ || !same) && !o.stamp.full_snapshot)
        return fail(Status::gap);
    if (ready_ && same && o.stamp.sequence < state_.quote.stamp.sequence)
        return fail(Status::gap);
    if (ready_ && same && !o.stamp.full_snapshot &&
        (state_.quote.stamp.sequence == UINT64_MAX ||
         o.stamp.sequence != state_.quote.stamp.sequence + 1))
        return fail(Status::gap);
    FeatureState next{};
    next.quote = o;
    next.computed = now;
    next.valid_until = until.value;
    next.spread.value = o.ask.value - o.bid.value;
    next.spread_ticks.value = next.spread.value / config_.tick.value;
    const long double depth = static_cast<long double>(o.bid_size.value) + o.ask_size.value;
    next.imbalance_known = depth > 0;
    if (next.imbalance_known)
        // Nonnegative int64 quantities have an exactly representable signed
        // difference. Subtract before conversion: long double is only binary64
        // on Darwin arm64 and would otherwise erase small queue differences.
        next.imbalance = static_cast<double>(
            static_cast<long double>(o.bid_size.value - o.ask_size.value) / depth);
    if (ready_ && same && !o.stamp.full_snapshot) {
        const auto& p = state_.quote;
        // Branch form of the four-indicator best-price OFI. Equal prices
        // contribute queue changes; snapshot inventory never contributes flow.
        std::int64_t bid{}, ask{}, delta{}, cumulative{};
        if (o.bid.value > p.bid.value)
            bid = o.bid_size.value;
        else if (o.bid.value < p.bid.value)
            bid = -p.bid_size.value;
        else
            bid = o.bid_size.value - p.bid_size.value;
        if (o.ask.value < p.ask.value)
            ask = -o.ask_size.value;
        else if (o.ask.value > p.ask.value)
            ask = p.ask_size.value;
        else
            ask = p.ask_size.value - o.ask_size.value;
        if (!checked_add(bid, ask, delta) ||
            !checked_add(state_.ofi_since_snapshot.value, delta, cumulative))
            return fail(Status::overflow);
        next.ofi_event = {delta};
        next.ofi_since_snapshot = {cumulative};
    }
    next.status = Status::ok;
    state_ = next;
    ready_ = true;
    return {state_, Status::ok};
}
Result<FeatureState> FeatureEngine::current(Time now) const noexcept {
    if (!ready_)
        return {{}, Status::unavailable};
    if (now.value < state_.computed.value)
        return {{}, Status::future};
    if (now.value > state_.valid_until.value)
        return {{}, Status::stale};
    return {state_, Status::ok};
}
Result<Observation> top_from_levels(std::span<const BookLevel> levels, Stamp stamp) noexcept {
    Observation out{};
    out.stamp = stamp;
    for (const auto& level : levels) {
        if (level.price.value <= 0 || level.size.value < 0 ||
            (level.side != Side::buy && level.side != Side::sell))
            return {};
        if (level.size.value == 0)
            continue;
        auto& price = level.side == Side::buy ? out.bid : out.ask;
        const bool better =
            price.value == 0 || (level.side == Side::buy ? level.price.value > price.value
                                                         : level.price.value < price.value);
        if (better) {
            price = level.price;
        }
    }
    if (out.bid.value == 0 || out.ask.value == 0)
        return {{}, Status::unavailable};
    // Determine best prices first: overflowing depth at a worse price must
    // not make the top-of-book result depend on input iteration order.
    for (const auto& level : levels) {
        const auto price = level.side == Side::buy ? out.bid : out.ask;
        auto& size = level.side == Side::buy ? out.bid_size : out.ask_size;
        if (level.price == price && !checked_add(size.value, level.size.value, size.value))
            return {{}, Status::overflow};
    }
    return valid_quote(out) ? Result<Observation>{out, Status::ok} : Result<Observation>{};
}
Result<FeatureVector> feature_vector(const FeatureState& s) noexcept {
    if (s.version != feature_schema || s.status != Status::ok || !s.imbalance_known ||
        !valid_quote(s.quote) || !std::isfinite(s.imbalance) || std::abs(s.imbalance) > 1)
        return {};
    const long double depth =
        static_cast<long double>(s.quote.bid_size.value) + s.quote.ask_size.value;
    FeatureVector x{s.imbalance, static_cast<double>(s.spread_ticks.value),
                    static_cast<double>(static_cast<long double>(s.ofi_event.value) / depth),
                    static_cast<double>(std::log(depth))};
    for (const auto v : x)
        if (!std::isfinite(v))
            return {{}, Status::overflow};
    return {x, Status::ok};
}
} // namespace research::data
