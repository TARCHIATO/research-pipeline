#include "research/native_family.hpp"
#include <algorithm>
namespace research::native_family {
namespace ns = native_scenario;
namespace {
std::int32_t reflected(std::int32_t n) noexcept {
    return n > 64 ? 128 - n : n < -64 ? -128 - n : n;
}
void hash_word(provenance::Sha256& h, std::int64_t n) noexcept {
    std::array<std::uint8_t, 8> b{};
    auto u = static_cast<std::uint64_t>(n);
    for (unsigned i = 0; i < 8; ++i)
        b[i] = static_cast<std::uint8_t>(u >> (8 * i));
    (void)h.update(b);
}
} // namespace
native_actor::Config actor_config(const Config& c) {
    if (!ns::valid(c.source) || c.variant > Variant::hold4)
        throw std::invalid_argument("family config");
    native_actor::Config a{};
    a.epoch = c.source.epoch;
    a.policy = c.variant == Variant::cash       ? native_actor::Policy::cash
               : c.variant == Variant::learned4 ? native_actor::Policy::learned
                                                : native_actor::Policy::tracking;
    a.limit = {c.variant == Variant::tracking2 ? 2 : c.variant == Variant::tracking8 ? 8 : 4};
    a.liquidate = c.variant != Variant::hold4;
    a.forecast = c.model;
    a.financing = {true, native_financing::act365f, {1000000000}, 50000000, 20000000, 100000000};
    (void)native_actor::source_profile(a);
    return a;
}
bool valid(const Config& c) noexcept {
    try {
        (void)actor_config(c);
        return true;
    } catch (...) {
        return false;
    }
}
std::string binding(const Config& c) {
    const auto a = actor_config(c);
    const auto s = encode_source_config(native_actor::source_profile(a));
    const auto f = native_financing::encode(a.financing);
    const auto e = native_evaluator::encode(native_evaluator::configuration(a));
    if (!s || !f || !e)
        throw std::invalid_argument("family binding codec");
    const auto hash = [](std::span<const std::byte> b) {
        return provenance::hex(
            provenance::sha256({reinterpret_cast<const char*>(b.data()), b.size()}));
    };
    return "RPNATIVEFAMILYBINDING001\ncontract " + provenance::hex(provenance::sha256(contract)) +
           "\nfamily " + std::to_string(static_cast<unsigned>(c.source.family)) + "\nordinal " +
           std::to_string(c.source.ordinal) + "\nepoch " + std::to_string(c.source.epoch.value) +
           "\nvariant " + std::to_string(static_cast<unsigned>(c.variant)) + "\npublic_key " +
           provenance::hex(ns::public_key(c.source)) + "\npolicy " +
           std::to_string(static_cast<unsigned>(a.policy)) + "\nlimit " +
           std::to_string(a.limit.value) + "\nliquidate " + std::to_string(a.liquidate) +
           "\nsource " + hash(s.value.view()) + "\nfinancing " + hash(f.value.bytes) +
           "\nevaluation " + hash(e.value.bytes) + "\n";
}
Monitor::Monitor(ns::PublicId source) : source_(source) {
    auto first = native_protocol::draw(ns::public_key(source), 3, 2);
    if (!first)
        throw std::invalid_argument("family initial latent");
    latent_ = first.value ? 1 : -1;
}
Status Monitor::fail(Status s) noexcept {
    witness_.status = s;
    return s;
}
Result<TruthPoint> Monitor::observe(const ns::Quote& q, const ns::Truth& t) noexcept {
    if (witness_.status != Status::ok)
        return {{}, witness_.status};
    if (!ns::valid(q) || q.tick != witness_.quotes ||
        q.event.value != source_.epoch.value + static_cast<std::uint64_t>(q.tick) * ns::cadence)
        return {{}, fail(Status::gap)};
    auto next = witness_;
    TruthPoint point{t, 0, 0};
    std::int32_t mid{}, latent = latent_;
    if (q.segment == ns::Segment::warmup) {
        mid = static_cast<std::int32_t>((q.tick / 100) % 5);
        if (t.previous_latent || t.latent || t.bias || t.move_rate || t.proposed_delta || t.gap ||
            t.reflected || t.stress || q.bid != 10000 + mid - 1 || q.ask != 10000 + mid + 1 ||
            q.executed_bid || q.executed_ask != 1)
            return {{}, fail(Status::invalid)};
        ++next.warmup;
    } else {
        const auto tick = q.tick - ns::warmup;
        const auto family = source_.family;
        const bool score = q.segment == ns::Segment::score;
        const bool cluster = family == ns::Family::clustered_volatility && (tick / 500) % 2 == 1;
        const bool thin =
            score && family == ns::Family::thinning_liquidity && tick >= 5000 && tick < 7000;
        const bool stress =
            score &&
            (cluster || thin || (family == ns::Family::adverse_gap && tick >= 5000 && tick < 5100));
        const auto bias =
            family == ns::Family::null   ? 0
            : family == ns::Family::weak ? 50
            : family == ns::Family::decay
                ? static_cast<std::int32_t>(150 * (tick < 5000 ? 5000 - tick : 0) / 5000)
                : 150;
        const auto rate = cluster ? 100 : 20,
                   gap = family == ns::Family::adverse_gap && tick == 5000 ? -32 * latent_ : 0;
        if (t.previous_latent != latent_ || (t.latent != 1 && t.latent != -1) || t.bias != bias ||
            t.move_rate != rate || t.gap != gap || t.stress != stress || t.proposed_delta < -1 ||
            t.proposed_delta > 1)
            return {{}, fail(Status::invalid)};
        const auto proposed = mid_ + t.proposed_delta + gap;
        mid = reflected(proposed);
        latent = t.latent;
        const auto signal = family == ns::Family::inverted && tick >= 5000 ? -latent : latent;
        const auto bid = static_cast<std::uint64_t>((thin ? 10 : 550) + (thin ? 6 : 300) * signal),
                   ask = static_cast<std::uint64_t>((thin ? 10 : 550) - (thin ? 6 : 300) * signal);
        const auto spread = stress ? 8 : 2;
        const std::uint64_t volume = thin ? 0 : 10;
        auto eb = std::min(volume / 2, previous_bid_), ea = volume - eb;
        if (ea > previous_ask_) {
            ea = previous_ask_;
            eb = volume - ea;
        }
        if (t.reflected != (proposed > 64 || proposed < -64) || q.bid != 10000 + mid - spread / 2 ||
            q.ask != 10000 + mid + spread / 2 || q.bid_size != bid || q.ask_size != ask ||
            q.executed_bid != eb || q.executed_ask != ea || eb > previous_bid_)
            return {{}, fail(Status::invalid)};
        const std::int64_t up = static_cast<std::int64_t>(rate) * (500 + bias * latent_),
                           down = static_cast<std::int64_t>(rate) * (500 - bias * latent_),
                           stay = static_cast<std::int64_t>(1000 - rate) * 1000;
        point.expected_numerator = up * (reflected(mid_ + gap + 1) - mid_) +
                                   down * (reflected(mid_ + gap - 1) - mid_) +
                                   stay * (reflected(mid_ + gap) - mid_);
        point.realized_delta = mid - mid_;
        next.stress += stress;
        next.thin += thin;
        next.gaps += gap != 0;
        next.reflections += t.reflected;
        next.flips += latent != latent_;
        next.zero_flow += volume == 0;
        next.max_abs_step =
            std::max(next.max_abs_step, static_cast<std::uint64_t>(std::abs(point.realized_delta)));
        if (score) {
            ++next.score;
            next.score_delta += point.realized_delta;
            next.squared_score_delta +=
                static_cast<std::uint64_t>(point.realized_delta * point.realized_delta);
            next.score_expected_numerator += point.expected_numerator;
        } else {
            ++next.liquidation;
            next.liquidation_expected_numerator += point.expected_numerator;
        }
    }
    ++next.quotes;
    witness_ = next;
    mid_ = mid;
    latent_ = latent;
    previous_bid_ = q.bid_size;
    previous_ask_ = q.ask_size;
    return {point, Status::ok};
}
Driver::Driver(Config c, Observer observer, void* context, native_evaluator::SampleObserver points,
               void* point_context, native_actor::Observer records, void* record_context)
    : config_(c), generator_(c.source), monitor_(c.source), observer_(observer), context_(context) {
    runner_ = std::make_unique<native_evaluator::Runner>(
        actor_config(c), native_evaluator::Endpoint::scheduled, points, point_context, records,
        record_context);
}
Status Driver::step() noexcept {
    if (busy_ || finished_)
        return Status::wrong_state;
    if (status_ != Status::ok)
        return status_;
    busy_ = true;
    const auto next = generator_.next();
    if (!next) {
        busy_ = false;
        return next.status;
    }
    const auto q = next.value;
    const auto actor_status = runner_->step(q);
    const auto truth = monitor_.observe(q, generator_.evaluator_truth());
    auto encoded = ns::encode(q);
    if (encoded)
        (void)quote_hash_.update({reinterpret_cast<const std::uint8_t*>(encoded.value.bytes.data()),
                                  encoded.value.size});
    if (truth) {
        const auto& t = truth.value.truth;
        for (auto n :
             {static_cast<std::int64_t>(q.tick), static_cast<std::int64_t>(t.previous_latent),
              static_cast<std::int64_t>(t.latent), static_cast<std::int64_t>(t.bias),
              static_cast<std::int64_t>(t.move_rate), static_cast<std::int64_t>(t.proposed_delta),
              static_cast<std::int64_t>(t.gap), static_cast<std::int64_t>(t.reflected),
              static_cast<std::int64_t>(t.stress), truth.value.expected_numerator,
              truth.value.realized_delta})
            hash_word(truth_hash_, n);
    }
    const auto& a = actor().view();
    if (q.segment == ns::Segment::warmup && (a.submits || a.position.value || a.fees.value ||
                                             a.cash_postings || a.cash.value != 100000000000))
        warmup_fault_ = true;
    if (truth && observer_)
        observer_(context_, q, truth.value);
    status_ = actor_status != Status::ok ? actor_status
              : !truth                   ? truth.status
              : warmup_fault_            ? Status::invalid
                                         : Status::ok;
    busy_ = false;
    return status_;
}
ResultCase Driver::finish() noexcept {
    if (busy_) {
        ResultCase r{};
        r.status = Status::wrong_state;
        return r;
    }
    if (finished_)
        return result_;
    busy_ = true;
    finished_ = true;
    result_.evaluation = runner_->finish();
    result_.actor = actor().view();
    result_.witness = monitor_.witness();
    result_.status = status_;
    if (result_.status == Status::ok &&
        (result_.actor.fault != Status::ok || result_.evaluation.status != Status::ok ||
         result_.witness.status != Status::ok || warmup_fault_ ||
         (config_.variant == Variant::cash && result_.actor.submits)))
        result_.status = Status::invalid;
    result_.complete = result_.status == Status::ok && result_.witness.quotes == ns::total &&
                       result_.witness.warmup == ns::warmup && result_.witness.score == ns::score &&
                       result_.witness.liquidation == ns::liquidation;
    result_.quotes = quote_hash_.finish();
    result_.truth = truth_hash_.finish();
    result_.final_state = native_actor_journal::final_digest(result_.actor, result_.evaluation);
    busy_ = false;
    return result_;
}
} // namespace research::native_family
