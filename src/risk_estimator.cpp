#include "research/risk_estimator.hpp"
#include <algorithm>
#include <bit>
#include <limits>
namespace research::risk_estimator {
namespace {
using detail::Wide;
constexpr Wide wide_max = ~Wide{0};
bool multiply(Wide a, Wide b, Wide& out) noexcept {
    if (b && a > wide_max / b)
        return false;
    out = a * b;
    return true;
}
Wide rounded_up(Wide n, Wide d) noexcept {
    return n / d + (n % d != 0);
}
Result<Price> root_up(Wide n) noexcept {
    constexpr auto cap = static_cast<Wide>(INT64_MAX);
    if (n > cap * cap)
        return {{}, Status::overflow};
    std::uint64_t lo{}, hi = INT64_MAX;
    while (lo < hi) {
        auto mid = lo + (hi - lo) / 2;
        if (static_cast<Wide>(mid) * mid >= n)
            hi = mid;
        else
            lo = mid + 1;
    }
    return {{static_cast<std::int64_t>(lo)}, Status::ok};
}
Status quote_status(const Config& c, const Observation& o, Time now) noexcept {
    if (o.stamp.identity != c.identity)
        return Status::incompatible;
    if (o.stamp.quality != Quality::valid)
        return Status::unavailable;
    if (!o.stamp.sequence || o.bid.value <= 0 || o.ask.value < o.bid.value ||
        o.bid_size.value < 0 || o.ask_size.value < 0)
        return Status::invalid;
    if (o.stamp.available.value > now.value)
        return Status::future;
    if (now.value - o.stamp.available.value > c.ttl.value)
        return Status::stale;
    return Status::ok;
}
} // namespace
Status validate(const Config& c) noexcept {
    if (!c.identity.session || !c.identity.generation || !c.identity.instrument || !c.source ||
        !c.version || c.window > max_window || c.minimum_returns < 2 ||
        c.minimum_returns > c.window || !c.cadence.value || !c.risk_horizon.value ||
        !c.liquidation_horizon.value || !c.ttl.value ||
        static_cast<Wide>(c.window) * c.cadence.value > UINT64_MAX || c.sigma_floor.value <= 0 ||
        c.sigma_ceiling.value < c.sigma_floor.value || c.stress_floor.value < 0 ||
        c.stress_multiplier_ppm < risk_budget::ppm ||
        c.stress_multiplier_ppm > 100 * risk_budget::ppm || c.volume_floor.value < 0 ||
        c.volume_ceiling.value < c.volume_floor.value ||
        c.volume_ceiling.value > max_policy_quantity || c.volume_haircut_ppm > risk_budget::ppm ||
        c.declared_volume.value < 0 || c.volume_mode > VolumeMode::declared_scenario ||
        c.fee_per_asset.value < 0 || c.exit_cost_floor.value < 0 ||
        (c.volume_mode == VolumeMode::observed_trades && c.declared_volume.value != 0))
        return Status::invalid;
    return Status::ok;
}
Result<std::array<std::byte, image_size>> encode(const Config& c) noexcept {
    if (validate(c) != Status::ok)
        return {};
    std::array<std::byte, image_size> out{};
    std::size_t at{};
    const auto put = [&](std::uint64_t x, unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            out[at++] = static_cast<std::byte>(x & 255U);
            x >>= 8;
        }
    };
    for (char x : "RPEST001")
        if (x)
            put(static_cast<unsigned char>(x), 1);
    put(1, 4);
    put(c.identity.session, 8);
    put(c.identity.generation, 8);
    put(c.identity.instrument, 4);
    put(c.source, 8);
    put(c.version, 8);
    put(c.window, 4);
    put(c.minimum_returns, 4);
    for (auto x : {c.cadence.value, c.risk_horizon.value, c.liquidation_horizon.value, c.ttl.value})
        put(x, 8);
    for (auto x : {c.sigma_floor.value, c.sigma_ceiling.value, c.stress_floor.value})
        put(std::bit_cast<std::uint64_t>(x), 8);
    put(c.stress_multiplier_ppm, 4);
    put(std::bit_cast<std::uint64_t>(c.volume_floor.value), 8);
    put(std::bit_cast<std::uint64_t>(c.volume_ceiling.value), 8);
    put(c.volume_haircut_ppm, 4);
    put(std::bit_cast<std::uint64_t>(c.declared_volume.value), 8);
    put(static_cast<std::uint8_t>(c.volume_mode), 1);
    put(std::bit_cast<std::uint64_t>(c.fee_per_asset.value), 8);
    put(std::bit_cast<std::uint64_t>(c.exit_cost_floor.value), 8);
    if (at != out.size())
        return {{}, Status::incompatible};
    return {out, Status::ok};
}
Result<Config> decode(std::span<const std::byte> b) noexcept {
    if (b.size() != image_size)
        return {{}, Status::incompatible};
    std::size_t at{};
    const auto get = [&](unsigned n) {
        std::uint64_t v{};
        for (unsigned i = 0; i < n; ++i)
            v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at++])) << (8 * i);
        return v;
    };
    for (char x : "RPEST001")
        if (x && get(1) != static_cast<unsigned char>(x))
            return {{}, Status::incompatible};
    if (get(4) != 1)
        return {{}, Status::incompatible};
    Config c{};
    c.identity.session = get(8);
    c.identity.generation = get(8);
    c.identity.instrument = static_cast<std::uint32_t>(get(4));
    c.source = get(8);
    c.version = get(8);
    c.window = static_cast<std::uint32_t>(get(4));
    c.minimum_returns = static_cast<std::uint32_t>(get(4));
    c.cadence = {get(8)};
    c.risk_horizon = {get(8)};
    c.liquidation_horizon = {get(8)};
    c.ttl = {get(8)};
    c.sigma_floor = {std::bit_cast<std::int64_t>(get(8))};
    c.sigma_ceiling = {std::bit_cast<std::int64_t>(get(8))};
    c.stress_floor = {std::bit_cast<std::int64_t>(get(8))};
    c.stress_multiplier_ppm = static_cast<std::uint32_t>(get(4));
    c.volume_floor = {std::bit_cast<std::int64_t>(get(8))};
    c.volume_ceiling = {std::bit_cast<std::int64_t>(get(8))};
    c.volume_haircut_ppm = static_cast<std::uint32_t>(get(4));
    c.declared_volume = {std::bit_cast<std::int64_t>(get(8))};
    c.volume_mode = static_cast<VolumeMode>(get(1));
    c.fee_per_asset = {std::bit_cast<std::int64_t>(get(8))};
    c.exit_cost_floor = {std::bit_cast<std::int64_t>(get(8))};
    const auto canonical = encode(c);
    if (!canonical || !std::equal(b.begin(), b.end(), canonical.value.begin()))
        return {};
    return {c, Status::ok};
}
Status Estimator::break_stream(Status s) noexcept {
    fault_ = s;
    return s;
}
Status Estimator::restart(const Observation& o, Time now) noexcept {
    if (validate(config_) != Status::ok)
        return break_stream(Status::invalid);
    if (now.value < clock_.value)
        return break_stream(Status::future);
    const auto s = quote_status(config_, o, now);
    if (s != Status::ok)
        return break_stream(s);
    if (!o.stamp.full_snapshot)
        return break_stream(Status::gap);
    if (started_ && (o.stamp.available.value < latest_.stamp.available.value ||
                     o.stamp.sequence < latest_.stamp.sequence))
        return break_stream(Status::conflict);
    ring_ = {};
    squares_ = volumes_ = 0;
    next_ = count_ = 0;
    latest_ = o;
    clock_ = now;
    fault_ = Status::ok;
    started_ = true;
    sampled_ = false;
    return Status::ok;
}
Status Estimator::push(const Sample& s, Time now) noexcept {
    if (validate(config_) != Status::ok)
        return break_stream(Status::invalid);
    if (!started_)
        return Status::wrong_state;
    if (fault_ != Status::ok)
        return fault_;
    if (now.value < clock_.value)
        return break_stream(Status::future);
    clock_ = now;
    auto valid = quote_status(config_, s.quote, now);
    if (valid != Status::ok)
        return break_stream(valid);
    if (sampled_ && s == last_sample_)
        return Status::duplicate;
    if (s.quote.stamp.sequence <= latest_.stamp.sequence ||
        s.quote.stamp.available.value <= latest_.stamp.available.value)
        return break_stream(Status::conflict);
    const auto end = advance(latest_.stamp.available, config_.cadence);
    if (!end || latest_.stamp.sequence == UINT64_MAX)
        return break_stream(Status::overflow);
    if (s.interval_begin != latest_.stamp.available || s.quote.stamp.available != end.value ||
        s.quote.stamp.sequence != latest_.stamp.sequence + 1)
        return break_stream(Status::gap);
    if (s.interval_market_volume.value < 0 ||
        (config_.volume_mode == VolumeMode::observed_trades && !s.volume_complete) ||
        (config_.volume_mode == VolumeMode::declared_scenario &&
         (s.volume_complete || s.interval_market_volume.value != 0)))
        return break_stream(Status::unavailable);
    using ledger_detail::SignedWide;
    const SignedWide delta = static_cast<SignedWide>(s.quote.bid.value) + s.quote.ask.value -
                             latest_.bid.value - latest_.ask.value;
    const auto magnitude = static_cast<Wide>(delta < 0 ? -delta : delta);
    Wide square{};
    if (!multiply(magnitude, magnitude, square))
        return break_stream(Status::overflow);
    const auto old = count_ == config_.window ? ring_[next_] : Entry{};
    auto sum = squares_ - old.square;
    auto vol = volumes_ - old.volume;
    const auto added_volume = static_cast<std::uint64_t>(s.interval_market_volume.value);
    if (square > wide_max - sum || added_volume > wide_max - vol)
        return break_stream(Status::overflow);
    squares_ = sum + square;
    volumes_ = vol + added_volume;
    ring_[next_] = {square, added_volume};
    next_ = (next_ + 1) % config_.window;
    count_ = std::min(count_ + 1, config_.window);
    latest_ = s.quote;
    last_sample_ = s;
    sampled_ = true;
    return Status::ok;
}
Estimate Estimator::read(Time now) const noexcept {
    Estimate out{};
    out.returns = count_;
    out.end = latest_.stamp.available;
    out.begin = {out.end.value - static_cast<std::uint64_t>(count_) * config_.cadence.value};
    out.squared_hi = static_cast<std::uint64_t>(squares_ >> 64);
    out.squared_lo = static_cast<std::uint64_t>(squares_);
    out.volume_hi = static_cast<std::uint64_t>(volumes_ >> 64);
    out.volume_lo = static_cast<std::uint64_t>(volumes_);
    const auto fail = [&](Status s, Reason r) {
        out.status = s;
        out.reason = r;
        return out;
    };
    if (validate(config_) != Status::ok)
        return fail(Status::invalid, Reason::invalid_config);
    if (!started_)
        return out;
    if (fault_ != Status::ok)
        return fail(fault_, Reason::broken_stream);
    if (now.value < clock_.value || now.value < out.end.value)
        return fail(Status::future, Reason::future);
    if (now.value - out.end.value > config_.ttl.value)
        return fail(Status::stale, Reason::stale);
    if (count_ < config_.minimum_returns)
        return fail(Status::unavailable, Reason::warming);
    Wide numerator{};
    if (!multiply(squares_, config_.risk_horizon.value, numerator))
        return fail(Status::overflow, Reason::numeric);
    const auto sigma = root_up(rounded_up(numerator, Wide{4} * count_ * config_.cadence.value));
    if (!sigma)
        return fail(sigma.status, Reason::numeric);
    out.raw_sigma = sigma.value;
    if (sigma.value.value > config_.sigma_ceiling.value)
        return fail(Status::infeasible, Reason::sigma_above_ceiling);
    auto used_sigma = std::max(sigma.value.value, config_.sigma_floor.value);
    if (used_sigma > sigma.value.value)
        out.flags |= Flag::sigma_floored;
    Wide volume{};
    if (config_.volume_mode == VolumeMode::declared_scenario) {
        volume = static_cast<Wide>(config_.declared_volume.value);
        out.flags |= Flag::declared_capacity;
    } else {
        if (!multiply(volumes_, config_.liquidation_horizon.value, numerator))
            return fail(Status::overflow, Reason::numeric);
        volume = numerator / (static_cast<Wide>(count_) * config_.cadence.value);
    }
    if (volume > INT64_MAX)
        return fail(Status::overflow, Reason::numeric);
    out.raw_volume = {static_cast<std::int64_t>(volume)};
    volume = volume * config_.volume_haircut_ppm / risk_budget::ppm;
    out.haircutted_volume = {static_cast<std::int64_t>(volume)};
    if (volume < static_cast<Wide>(config_.volume_floor.value)) {
        volume = 0;
        out.flags |= Flag::volume_below_floor;
    }
    if (volume > static_cast<Wide>(config_.volume_ceiling.value)) {
        volume = static_cast<Wide>(config_.volume_ceiling.value);
        out.flags |= Flag::volume_capped;
    }
    const auto stressed =
        rounded_up(static_cast<Wide>(used_sigma) * config_.stress_multiplier_ppm, risk_budget::ppm);
    const auto touch = (static_cast<Wide>(latest_.ask.value - latest_.bid.value) + 1) / 2 +
                       static_cast<Wide>(config_.fee_per_asset.value);
    const auto expiry = advance(out.end, config_.ttl);
    if (stressed > INT64_MAX || touch > INT64_MAX || !expiry)
        return fail(Status::overflow, Reason::numeric);
    out.inputs = {latest_.stamp,
                  out.end,
                  expiry.value,
                  config_.risk_horizon,
                  config_.liquidation_horizon,
                  {used_sigma},
                  {std::max(static_cast<std::int64_t>(stressed), config_.stress_floor.value)},
                  {std::max(static_cast<std::int64_t>(touch), config_.exit_cost_floor.value)},
                  {static_cast<std::int64_t>(volume)},
                  config_.source,
                  config_.version,
                  config_.volume_mode == VolumeMode::declared_scenario
                      ? risk_budget::Origin::declared_scenario
                      : risk_budget::Origin::causal_estimate};
    out.status = Status::ok;
    out.reason = Reason::none;
    return out;
}
} // namespace research::risk_estimator
