#include "research/native_evaluator.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace research::native_evaluator {
namespace {
__extension__ typedef unsigned __int128 Wide;
using Signed = ledger_detail::SignedWide;
constexpr Wide maximum = ~Wide{0};
Wide number(Area a) noexcept {
    return (static_cast<Wide>(a.hi) << 64U) | a.lo;
}
bool accumulate(Area& a, Wide rate, std::uint64_t ns) noexcept {
    if (ns && rate > maximum / ns)
        return false;
    const Wide delta = rate * ns, old = number(a);
    if (old > maximum - delta)
        return false;
    const auto n = old + delta;
    a = {static_cast<std::uint64_t>(n), static_cast<std::uint64_t>(n >> 64U)};
    return true;
}
double as_double(Area a) noexcept {
    return std::ldexp(static_cast<double>(a.hi), 64) + static_cast<double>(a.lo);
}
std::uint64_t bounded(std::uint64_t left, std::uint64_t right, std::uint64_t end) noexcept {
    return end <= left ? 0 : std::min(right, end) - left;
}
Point value(Config c, const Sample& s) noexcept {
    Point p{};
    p.at = s.at;
    p.before = s.before;
    p.event_sequence = s.event_sequence;
    if (!s.quote_known || s.quote.stamp.identity != c.identity ||
        s.quote.stamp.quality != Quality::valid || s.quote.stamp.available.value > s.at.value ||
        s.quote.bid.value <= 0 || s.quote.ask.value < s.quote.bid.value) {
        p.status = Status::unavailable;
        return p;
    }
    const auto q = s.account.position.value;
    if (q < -max_policy_quantity || q > max_policy_quantity) {
        p.status = Status::invalid;
        return p;
    }
    const Signed reserve = static_cast<Signed>(std::abs(q)) * c.exit_fee.value;
    const Signed unposted = static_cast<Signed>(s.funding.unposted[0].value) -
                            s.funding.unposted[1].value + s.funding.unposted[2].value;
    const Signed posted = static_cast<Signed>(s.account.cash.value) +
                          static_cast<Signed>(q) * (q >= 0 ? s.quote.bid.value : s.quote.ask.value);
    if (!ledger_detail::narrow(reserve, p.exit_reserve.value) ||
        !ledger_detail::narrow(unposted, p.unposted_expense.value) ||
        !ledger_detail::narrow(posted, p.posted_equity.value) ||
        !ledger_detail::narrow(posted - reserve - unposted, p.equity.value)) {
        p.status = Status::overflow;
        return p;
    }
    p.marked = true;
    p.fresh = s.at.value - s.quote.stamp.available.value <= c.quote_age.value;
    p.status = p.fresh ? Status::ok : Status::stale;
    return p;
}
} // namespace
bool valid(Config c) noexcept {
    return c.identity.session && c.identity.generation && c.identity.instrument &&
           c.begin.value > 0 && c.begin.value < c.score_end.value &&
           c.score_end.value < c.end.value &&
           c.end.value <= static_cast<std::uint64_t>(INT64_MAX) && c.exit_fee.value >= 0 &&
           c.quote_age.value > 0 && c.quote_age.value <= static_cast<std::uint64_t>(INT64_MAX) &&
           c.expected_quotes > 0 && c.expected_quotes <= 1000000 &&
           c.endpoint <= Endpoint::scheduled;
}
Result<Bytes> encode(Config c) noexcept {
    if (!valid(c))
        return {{}, Status::invalid};
    Bytes b{};
    std::size_t at{};
    const auto put = [&](std::uint64_t v, unsigned n) {
        for (unsigned j = 0; j < n; ++j)
            b.bytes[at++] = static_cast<std::byte>((v >> (8 * j)) & 255U);
    };
    put(1, 4);
    put(c.identity.session, 8);
    put(c.identity.generation, 8);
    put(c.identity.instrument, 4);
    put(c.begin.value, 8);
    put(c.score_end.value, 8);
    put(c.end.value, 8);
    put(static_cast<std::uint64_t>(c.exit_fee.value), 8);
    put(c.quote_age.value, 8);
    put(c.expected_quotes, 4);
    put(static_cast<unsigned>(c.endpoint), 1);
    return {b, Status::ok};
}
Result<Config> decode(std::span<const std::byte> b) noexcept {
    if (b.size() != 69)
        return {{}, Status::invalid};
    std::size_t at{};
    const auto get = [&](unsigned n) {
        std::uint64_t v{};
        for (unsigned j = 0; j < n; ++j)
            v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at++])) << (8 * j);
        return v;
    };
    if (get(4) != 1)
        return {{}, Status::invalid};
    Config c{};
    c.identity = {get(8), get(8), static_cast<std::uint32_t>(get(4))};
    c.begin = {get(8)};
    c.score_end = {get(8)};
    c.end = {get(8)};
    const auto fee = get(8);
    if (fee > static_cast<std::uint64_t>(INT64_MAX))
        return {{}, Status::invalid};
    c.exit_fee = {static_cast<std::int64_t>(fee)};
    c.quote_age = {get(8)};
    c.expected_quotes = static_cast<std::uint32_t>(get(4));
    const auto end = get(1);
    if (end > 1)
        return {{}, Status::invalid};
    c.endpoint = static_cast<Endpoint>(end);
    return {c, valid(c) ? Status::ok : Status::invalid};
}
Sample capture(bool before, const Event& event, const SessionEngine& core,
               const native_financing::State& funding) noexcept {
    Sample s{};
    s.before = before;
    s.at = event.available;
    s.event_sequence = event.sequence;
    s.kind = event.kind;
    s.account_sequence = core.sequence();
    s.digest = core.digest();
    s.account = core.account();
    s.funding = funding;
    const auto& out = core.last_outcome();
    s.event_status = before ? Status::ok : out.status;
    s.observation_accepted = !before && event.kind == EventKind::observation &&
                             core.observation_event_sequence() == event.sequence;
    const auto* q = core.observation();
    s.quote_known = q != nullptr;
    if (q)
        s.quote = *q;
    const auto permission = before ? core.safety(event.available).permission : out.permission;
    s.increase = permission.may_increase;
    s.reduce = permission.may_reduce;
    s.capital_breached = core.capital().breached;
    s.risk_breached = out.risk_status == Status::ok && out.risk_plan.view.breached != 0;
    s.hard_fault = core.risk_fault() != Status::ok;
    s.assessment_end = {UINT64_MAX};
    const auto boundary = [&](std::uint64_t t) {
        if (t > s.at.value)
            s.assessment_end.value = std::min(s.assessment_end.value, t);
    };
    const auto expires = [&](std::uint64_t t) {
        if (t < UINT64_MAX)
            boundary(t + 1);
    };
    if (q) {
        const auto base = q->stamp.available.value;
        const auto cfg = core.config().supervision;
        if (base <= UINT64_MAX - cfg.degrade_after.value)
            expires(base + cfg.degrade_after.value);
        if (base <= UINT64_MAX - cfg.expire_after.value)
            expires(base + cfg.expire_after.value);
    }
    if (out.decision.id)
        expires(out.target_policy.valid_until.value);
    if (core.config().native_control.required && out.native.status == Status::ok)
        expires(out.native.valid_until.value);
    if (core.config().risk_control.enabled && out.risk_version)
        expires(out.risk_valid_until.value);
    if (core.cost_runtime().enabled) {
        boundary(core.cost_runtime().available.value);
        expires(core.cost_runtime().valid_until.value);
    }
    if (core.config().closeout.enabled) {
        boundary(core.config().closeout.begin.value);
        boundary(core.config().closeout.deadline.value);
    }
    return s;
}
Evaluator::Evaluator(Config c) : config_(c) {
    if (!valid(c))
        throw std::invalid_argument("native evaluator config");
}
Status Evaluator::fail(Status s) noexcept {
    summary_.status = s;
    summary_.hard_fault = true;
    return s;
}
Status Evaluator::interval(const Sample& now) noexcept {
    if (!have_previous_)
        return Status::ok;
    const auto left = std::max(config_.begin.value, previous_.at.value),
               right = std::min(config_.end.value, now.at.value);
    if (right <= left)
        return Status::ok;
    const auto dt = right - left;
    summary_.observed.value += dt;
    const auto q = previous_.account.position.value, pb = previous_.account.pending_buy.value,
               ps = previous_.account.pending_sell.value;
    if (q < -max_policy_quantity || q > max_policy_quantity || pb < 0 || ps < 0)
        return Status::invalid;
    const auto absq = static_cast<Wide>(std::abs(q));
    const Signed lo = static_cast<Signed>(q) - ps, hi = static_cast<Signed>(q) + pb;
    const Wide committed = static_cast<Wide>(std::max(lo < 0 ? -lo : lo, hi < 0 ? -hi : hi));
    const auto score_right = std::min(right, config_.score_end.value);
    const auto score_dt = score_right > left ? score_right - left : 0;
    summary_.score_observed.value += score_dt;
    if (!accumulate(summary_.asset_time, absq, dt) ||
        !accumulate(summary_.committed_time, committed, dt) ||
        !accumulate(summary_.score_asset_time, absq, score_dt) ||
        !accumulate(summary_.score_committed_time, committed, score_dt))
        return Status::overflow;
    if (previous_.quote_known && previous_.quote.stamp.identity == config_.identity &&
        previous_.quote.stamp.quality == Quality::valid && previous_.quote.bid.value > 0 &&
        previous_.quote.ask.value >= previous_.quote.bid.value &&
        previous_.quote.stamp.available.value <= left && previous_.quote.ask.value > 0) {
        const auto until = previous_.quote.stamp.available.value + config_.quote_age.value + 1;
        const auto fresh = bounded(left, right, until);
        summary_.fresh.value += fresh;
        summary_.score_fresh.value += bounded(left, std::max(left, score_right), until);
        const Wide notional = absq * static_cast<std::uint64_t>(previous_.quote.ask.value);
        if (!accumulate(summary_.notional_time, notional, fresh) ||
            !accumulate(summary_.score_notional_time, notional,
                        bounded(left, std::max(left, score_right), until)))
            return Status::overflow;
    }
    const auto assessed = bounded(left, right, previous_.assessment_end.value);
    summary_.assessed.value += assessed;
    if (previous_.increase)
        summary_.increase.value += assessed;
    if (previous_.reduce)
        summary_.reduce.value += assessed;
    if (previous_.capital_breached)
        summary_.capital_breach.value += assessed;
    if (previous_.risk_breached)
        summary_.risk_breach.value += assessed;
    return Status::ok;
}
Status Evaluator::observe(const Sample& s) noexcept {
    if (summary_.finished)
        return Status::wrong_state;
    if (summary_.status != Status::ok)
        return summary_.status;
    if (s.at.value > config_.end.value || (have_previous_ && s.at.value < previous_.at.value))
        return fail(Status::invalid);
    if (s.before) {
        if (awaiting_after_ || s.event_sequence != summary_.events + 1 ||
            s.account_sequence + 1 != s.event_sequence)
            return fail(Status::gap);
        awaiting_after_ = true;
        pending_event_ = s.event_sequence;
        pending_kind_ = s.kind;
    } else {
        if (!awaiting_after_ || s.event_sequence != pending_event_ ||
            s.account_sequence != s.event_sequence || s.kind != pending_kind_ ||
            s.at != previous_.at)
            return fail(Status::gap);
        awaiting_after_ = false;
        ++summary_.events;
        if (s.observation_accepted)
            ++summary_.quotes;
        if (s.event_status != Status::ok)
            ++summary_.rejected_events;
    }
    const auto status = interval(s);
    if (status != Status::ok)
        return fail(status);
    ++summary_.samples;
    point_ = value(config_, s);
    if (point_.status == Status::invalid || point_.status == Status::overflow)
        return fail(point_.status);
    if (s.at.value >= config_.begin.value) {
        if (point_.status != Status::ok)
            valuation_gap_ = true;
        if (!started_) {
            started_ = true;
            if (s.at != config_.begin)
                return fail(Status::gap);
            summary_.initial_defined = point_.status == Status::ok;
            summary_.initial_equity = point_.equity;
            summary_.peak = point_.equity;
        }
        if (s.hard_fault)
            summary_.hard_fault = true;
        if (point_.status == Status::ok) {
            summary_.peak.value = std::max(summary_.peak.value, point_.equity.value);
            std::int64_t drawdown{};
            if (!ledger_detail::narrow(
                    static_cast<Signed>(summary_.peak.value) - point_.equity.value, drawdown))
                return fail(Status::overflow);
            summary_.max_drawdown.value = std::max(summary_.max_drawdown.value, drawdown);
            if (summary_.peak.value > 0)
                summary_.max_relative_drawdown = std::max(
                    summary_.max_relative_drawdown,
                    static_cast<double>(drawdown) / static_cast<double>(summary_.peak.value));
            if (point_.equity.value <= 0)
                summary_.hard_fault = true;
        }
        summary_.final_defined = point_.status == Status::ok;
        summary_.final_equity = point_.equity;
        summary_.exit_reserve = point_.exit_reserve;
        summary_.unposted_expense = point_.unposted_expense;
        summary_.cash = s.account.cash;
        summary_.fees = s.account.fees;
        summary_.financing = s.account.financing;
        summary_.position = s.account.position;
        summary_.pending_buy = s.account.pending_buy;
        summary_.pending_sell = s.account.pending_sell;
    }
    point_.peak = summary_.peak;
    point_.max_drawdown = summary_.max_drawdown;
    point_.max_relative_drawdown = summary_.max_relative_drawdown;
    summary_.observed_end = s.at;
    previous_ = s;
    have_previous_ = true;
    return Status::ok;
}
Summary Evaluator::finish(const native_actor::View& view) noexcept {
    if (summary_.finished)
        return summary_;
    summary_.finished = true;
    summary_.hard_fault = summary_.hard_fault || view.fault != Status::ok;
    summary_.censored =
        valuation_gap_ || !summary_.initial_defined || !summary_.final_defined || !view.finished ||
        view.censored || awaiting_after_ || !started_ || summary_.observed_end != config_.end ||
        summary_.observed.value != config_.end.value - config_.begin.value ||
        summary_.fresh != summary_.observed || summary_.quotes != config_.expected_quotes ||
        summary_.position.value || summary_.pending_buy.value || summary_.pending_sell.value ||
        view.funding.pending ||
        std::any_of(view.funding.unposted.begin(), view.funding.unposted.end(),
                    [](Money m) { return m.value != 0; });
    summary_.return_defined = summary_.status == Status::ok && !summary_.censored &&
                              !summary_.hard_fault && summary_.initial_defined &&
                              summary_.final_defined && summary_.initial_equity.value > 0;
    if (summary_.initial_defined && summary_.final_defined &&
        !ledger_detail::narrow(static_cast<Signed>(summary_.final_equity.value) -
                                   summary_.initial_equity.value,
                               summary_.pnl.value)) {
        summary_.status = Status::overflow;
        summary_.hard_fault = true;
        summary_.return_defined = false;
    }
    if (summary_.return_defined)
        summary_.simple_return = static_cast<double>(summary_.pnl.value) /
                                 static_cast<double>(summary_.initial_equity.value);
    summary_.exposure_defined =
        summary_.status == Status::ok &&
        summary_.score_observed.value == config_.score_end.value - config_.begin.value;
    if (summary_.exposure_defined)
        summary_.average_score_inventory =
            as_double(summary_.score_asset_time) /
            static_cast<double>(config_.score_end.value - config_.begin.value);
    return summary_;
}
Config configuration(const native_actor::Config& c, Endpoint endpoint) {
    const auto source = native_actor::source_profile(c);
    return {source.account.identity,
            {c.epoch.value +
             static_cast<std::uint64_t>(native_scenario::warmup) * native_scenario::cadence + 205},
            {c.epoch.value +
             static_cast<std::uint64_t>(native_scenario::warmup + native_scenario::score) *
                 native_scenario::cadence +
             205},
            {c.epoch.value +
             static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence + 205},
            source.account.fee_per_asset,
            source.account.supervision.degrade_after,
            native_scenario::total,
            endpoint};
}
Runner::Runner(native_actor::Config c, Endpoint endpoint, SampleObserver observer, void* context,
               native_actor::Observer record, void* record_context)
    : evaluator_(configuration(c, endpoint)), observer_(observer), context_(context) {
    actor_ = std::make_unique<native_actor::Actor>(c, record, record_context, account, this);
}
void Runner::account(void* p, bool before, const Event& e, const SessionEngine& core,
                     const native_financing::State& funding) noexcept {
    auto& self = *static_cast<Runner*>(p);
    const auto sample = capture(before, e, core, funding);
    (void)self.evaluator_.observe(sample);
    if (self.observer_)
        self.observer_(self.context_, sample, self.evaluator_.point());
}
Status Runner::step(const native_scenario::Quote& q, bool complete) noexcept {
    if (finished_)
        return Status::wrong_state;
    return actor_->step(q, complete);
}
Summary Runner::finish() noexcept {
    if (!finished_) {
        const auto view = evaluator_.config().endpoint == Endpoint::scheduled
                              ? actor_->finish_terminal()
                              : actor_->finish();
        result_ = evaluator_.finish(view);
        finished_ = true;
    }
    return result_;
}
Status Cohort::add(std::uint64_t id, const Summary& s) noexcept {
    if (!id)
        return Status::invalid;
    if (stats_.cases == ids_.size())
        return Status::capacity;
    for (std::size_t n = 0; n < stats_.cases; ++n)
        if (ids_[n] == id)
            return Status::conflict;
    if (s.return_defined &&
        (!std::isfinite(s.simple_return) || !std::isfinite(s.max_relative_drawdown) ||
         s.max_relative_drawdown < 0))
        return Status::invalid;
    ids_[stats_.cases++] = id;
    if (s.censored)
        ++stats_.censored;
    if (s.hard_fault || s.status != Status::ok)
        ++stats_.faults;
    if (!s.finished || s.status != Status::ok || !s.return_defined || s.censored || s.hard_fault)
        return Status::unavailable;
    ++stats_.eligible;
    const auto delta = s.simple_return - stats_.mean;
    stats_.mean += delta / static_cast<double>(stats_.eligible);
    m2_ += delta * (s.simple_return - stats_.mean);
    stats_.mean_relative_drawdown += (s.max_relative_drawdown - stats_.mean_relative_drawdown) /
                                     static_cast<double>(stats_.eligible);
    return Status::ok;
}
Statistics Cohort::statistics() const noexcept {
    auto s = stats_;
    if (s.eligible == s.cases && s.eligible >= 2 && std::isfinite(m2_) && m2_ >= 0) {
        s.sample_sd = std::sqrt(m2_ / static_cast<double>(s.eligible - 1));
        s.defined = std::isfinite(s.sample_sd) && s.sample_sd > 1e-12;
        if (s.defined)
            s.sharpe = s.mean / s.sample_sd;
    }
    return s;
}
} // namespace research::native_evaluator
