#pragma once
#include "research/legacy_dimensions.hpp"
#include "research/native_book.hpp"
#include "research/session.hpp"
#include <cmath>
#include <memory>
#include <stdexcept>
namespace research {
// Mirrors only the accepted input history and native horizon selection. The
// native M3 still computes its signal; the observer supplies independent
// arithmetic evidence to the boundary, never a directional forecast.
class NativeVarianceObserver final {
    static constexpr std::size_t capacity = 1U << 17U, mask = capacity - 1;
    std::array<Time, capacity> times_{};
    std::array<double, capacity> prefixes_{};
    std::uint64_t count_{};
    double last_log_{}, prefix_{};

  public:
    void reset() noexcept {
        count_ = 0;
        prefix_ = last_log_ = 0;
    }
    [[nodiscard]] Status observe(const macro_scale_bridge::KineticState& input) noexcept {
        if (input.timestamp_ns <= 0 || !std::isfinite(input.mid_price) || input.mid_price <= 0 ||
            count_ == UINT64_MAX)
            return Status::invalid;
        const Time now{static_cast<std::uint64_t>(input.timestamp_ns)};
        if (count_ != 0 && now.value <= times_[(count_ - 1) & mask].value)
            return Status::invalid;
        const auto log = std::log(input.mid_price);
        if (count_ != 0) {
            const auto r = log - last_log_;
            prefix_ += r * r;
        }
        times_[count_ & mask] = now;
        prefixes_[count_ & mask] = prefix_;
        last_log_ = log;
        ++count_;
        return Status::ok;
    }
    [[nodiscard]] Result<dimensional::VarianceWindowEvidence>
    evidence(const macro_scale_bridge::MacroSignal& output) const noexcept {
        if (count_ < macro_scale_bridge::kWarmupTicks ||
            output.status != macro_scale_bridge::EngineStatus::READY)
            return {{}, Status::unavailable};
        const auto current = count_ - 1;
        const auto end = times_[current & mask];
        if (output.timestamp_ns != static_cast<std::int64_t>(end.value) ||
            !std::isfinite(output.tau_star_ms) || output.tau_star_ms <= 0)
            return {};
        double nearest = std::numeric_limits<double>::infinity();
        std::size_t selected{};
        for (const auto h : macro_scale_bridge::kVarianceHorizons) {
            const auto delta = end.value - times_[(current - h) & mask].value;
            const auto distance = std::abs(static_cast<double>(delta) - output.tau_star_ms * 1e6);
            if (distance < nearest) {
                nearest = distance;
                selected = h;
            }
        }
        return {{1, times_[(current - selected) & mask], end, selected,
                 prefixes_[current & mask] - prefixes_[(current - selected) & mask]},
                Status::ok};
    }
};
struct NativeComposerConfig final {
    BridgeConfig bridge{};
    dimensional::NativeUnitContract units{};
    macro_scale_bridge::EngineConfig macro{};
    kinetic_hjb::EngineConfig hjb{};
    dimensional::VarianceWindowPolicy window{};
    Duration action_step{};
    std::uint64_t control_source{};
};
struct NativePublication final {
    Status source_status{Status::unavailable}, controller_status{Status::unavailable};
    bool observation_published{}, macro_ready{};
    double sigma_annual{}, sigma_absolute{}, rate{};
    dimensional::VarianceWindowEvidence evidence{};
    EventOutcome outcome{};
};
template <std::size_t Capacity = 64> class NativeComposer final {
    NativeComposerConfig config_{};
    kinetic::pipeline::KineticPipeline<Capacity> m2_;
    NativeBookBridge<Capacity> book_;
    dimensional::NativeDimensionBridge dimensions_;
    std::unique_ptr<macro_scale_bridge::FilteredMartingaleEngine> m3_;
    dimensional::DimensionedM5<> m5_;
    NativeVarianceObserver observer_;
    kinetic::pipeline::DensityExecutionPlan density_plan_;
    Time exchange_{}, last_now_{}, analytic_exchange_{};
    std::uint64_t quote_sequence_{};
    bool dirty_{}, needs_snapshot_{true};
    [[nodiscard]] bool compatible(const SessionEngine& core) const noexcept {
        return core.valid_config() && core.config().native_control.required &&
               core.market_identity() == config_.units.identity &&
               core.config().native_control.source == config_.control_source &&
               core.config().native_control.minimum_interval == config_.action_step;
    }
    void invalidate(Status reason) noexcept {
        book_.invalidate(reason);
        m5_.invalidate();
        needs_snapshot_ = true;
    }
    template <class Emit>
    [[nodiscard]] NativePublication block(const SessionEngine& core, Emit&& emit, Time now,
                                          Status reason) {
        NativePublication out{};
        out.source_status = book_.status();
        out.controller_status = reason;
        Event vote{};
        vote.sequence = core.sequence() + 1;
        vote.available = now;
        vote.kind = EventKind::native_control;
        vote.native = {core.native_counter() + 1,
                       core.config().native_control.source,
                       core.config().identity,
                       core.sequence(),
                       0,
                       0,
                       now,
                       {},
                       reason};
        vote.native.parent_id =
            core.config().tracking.mode == Mode::parent_execution ? core.parent().mandate.id : 0;
        out.outcome = emit(vote);
        return out;
    }
    template <class Emit>
    [[nodiscard]] NativePublication control(const SessionEngine& core, Emit&& emit, Time now,
                                            NativePublication out) {
        const auto& before = core.last_outcome();
        const bool parent_mode = core.config().tracking.mode == Mode::parent_execution;
        const auto parent = core.parent();
        if (parent_mode && parent.phase != ParentPhase::active)
            return block(core, emit, now,
                         parent.stop == ParentStop::deadline ? Status::stale : Status::wrong_state);
        const auto target =
            !parent_mode && (before.capital.breached || before.capital.initial_gap.value > 0)
                ? Quantity{}
                : before.decision.target;
        const auto error =
            static_cast<double>(core.account().position.value) - static_cast<double>(target.value);
        const auto time_left = parent_mode ? seconds({parent.mandate.deadline.value - now.value})
                                           : config_.hjb.time_horizon_seconds;
        const auto elapsed = parent_mode ? config_.hjb.time_horizon_seconds -
                                               std::min(config_.hjb.time_horizon_seconds, time_left)
                                         : 0.0;
        const auto rate = m5_.rate(error, elapsed, now);
        if (!rate)
            return block(core, emit, now, rate.status);
        auto ttl = std::min({config_.units.maximum_age.value, config_.hjb.max_state_age_ns,
                             core.config().native_control.ttl.value});
        const auto expiry = advance({rate.value.metadata.timestamp_ns}, {ttl});
        if (!expiry || expiry.value.value < now.value)
            return block(core, emit, now, Status::stale);
        const auto interval = parent_mode ? std::min(seconds(config_.action_step), time_left)
                                          : seconds(config_.action_step);
        const double amount = std::abs(rate.value.optimal_rate) * interval;
        if (!std::isfinite(amount))
            return block(core, emit, now, Status::overflow);
        const auto maximum = core.config().tracking.max_child.value;
        const auto clipped = std::min(amount, static_cast<double>(maximum));
        const auto step = core.config().quantity_step.value;
        auto magnitude =
            static_cast<std::int64_t>(std::floor(clipped / static_cast<double>(step))) * step;
        if (parent_mode && core.config().parent.round_final_lot && parent.available.value >= step &&
            time_left <= seconds(config_.action_step) && clipped > 0 && magnitude == 0)
            magnitude = step;
        const bool due = !core.native_granted() ||
                         now.value - core.native_grant_time().value >= config_.action_step.value;
        const Quantity delta{!due || core.epoch_pending()  ? 0
                             : rate.value.optimal_rate > 0 ? -magnitude
                                                           : magnitude};
        Event vote{};
        vote.sequence = core.sequence() + 1;
        vote.available = now;
        vote.kind = EventKind::native_control;
        vote.native = {core.native_counter() + 1,
                       core.config().native_control.source,
                       core.config().identity,
                       core.sequence(),
                       before.decision.basis.sequence,
                       before.decision.id,
                       expiry.value,
                       delta,
                       Status::ok};
        vote.native.parent_id = parent_mode ? parent.mandate.id : 0;
        out.rate = rate.value.optimal_rate;
        out.controller_status = Status::ok;
        out.outcome = emit(vote);
        return out;
    }

  public:
    explicit NativeComposer(NativeComposerConfig config)
        : config_(config), m2_(kinetic::pde::PdeParameters{}), book_(config.bridge),
          dimensions_(config.units),
          m3_(std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>(config.macro)),
          m5_(config.units, config.hjb),
          density_plan_(
              kinetic::pipeline::KineticPipeline<Capacity>::buildDensityExecutionPlan({}, 1)) {
        if (config.units.identity != config.bridge.destination ||
            config.units.tick != config.bridge.tick_size ||
            config.units.lot != config.bridge.lot_size ||
            config.units.year.value != config.macro.trading_seconds_per_year ||
            config.action_step.value == 0 || config.window.minimum_span.value == 0 ||
            config.control_source == 0 || config.hjb.max_state_age_ns == 0 ||
            !config.units.shared_monotonic_ns || !density_plan_.valid())
            throw std::invalid_argument("Incompatible native composition contract");
        kinetic::features::FeatureSnapshot probe_features{};
        probe_features.valid = true;
        probe_features.bid_depth = probe_features.ask_depth = 1;
        const Observation probe{{config.units.identity, 1, {1}, {1}, Quality::valid, true},
                                {100 * money_scale},
                                {100 * money_scale},
                                {1},
                                {1}};
        const auto probe_input = dimensions_.micro_quote(probe_features, probe, {0}, {.2}, {1});
        const dimensional::VarianceWindowEvidence evidence{
            1, {0}, {config.window.minimum_span.value}, config.window.minimum_returns, 0};
        if (!probe_input ||
            !dimensional::assess_variance_window({0}, config.units.year, evidence, config.window) ||
            seconds(config.action_step) > config.hjb.time_horizon_seconds)
            throw std::invalid_argument("Invalid native units, evidence policy or action step");
    }
    [[nodiscard]] Status bootstrap(const NativeSnapshot<Capacity>& snapshot, Time observed,
                                   Time now) noexcept {
        if (observed.value == 0 || observed.value > now.value || now.value < last_now_.value ||
            now.value - observed.value > config_.units.maximum_age.value) {
            invalidate(Status::stale);
            return Status::stale;
        }
        const auto status = book_.bootstrap(m2_, snapshot, now);
        m3_->reset_session();
        observer_.reset();
        m5_.invalidate();
        if (status != Status::ok) {
            needs_snapshot_ = true;
            return status;
        }
        analytic_exchange_ = {};
        needs_snapshot_ = false;
        dirty_ = true;
        exchange_ = observed;
        last_now_ = now;
        return Status::ok;
    }
    template <class Emit>
    [[nodiscard]] Status bootstrap_checked(const NativeSnapshot<Capacity>& snapshot, Time observed,
                                           Time now, const SessionEngine& core, Emit&& emit) {
        if (!compatible(core))
            return Status::incompatible;
        // Withdrawal is published before replacing any producer state.
        const auto stopped = block(core, emit, now, Status::unavailable);
        if (!stopped.outcome.consumed || stopped.outcome.status != Status::ok) {
            invalidate(Status::incompatible);
            return stopped.outcome.status;
        }
        return bootstrap(snapshot, observed, now);
    }
    [[nodiscard]] Status ingest(const core::InterpretationEvent& event, Time now) noexcept {
        book_.observe_export_boundary(event, now);
        if (needs_snapshot_)
            return book_.status();
        if (now.value < last_now_.value) {
            invalidate(Status::invalid);
            return Status::invalid;
        }
        last_now_ = now;
        const auto result = book_.apply(m2_, event, now);
        if (result != Status::ok) {
            invalidate(result);
            return result;
        }
        if (event.record_type ==
            static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent)) {
            if (event.exchange_timestamp < exchange_.value) {
                invalidate(Status::invalid);
                return Status::invalid;
            }
            exchange_ = {event.exchange_timestamp};
            dirty_ = true;
        }
        return Status::ok;
    }
    template <class Emit>
    [[nodiscard]] Status ingest_checked(const core::InterpretationEvent& event, Time now,
                                        const SessionEngine& core, Emit&& emit) {
        if (!compatible(core))
            return Status::incompatible;
        const auto status = ingest(event, now);
        if (status != Status::ok) {
            const auto blocked = block(core, emit, now, status);
            if (!blocked.outcome.consumed || blocked.outcome.status != Status::ok)
                return blocked.outcome.status;
        }
        return status;
    }
    template <class Emit>
    [[nodiscard]] NativePublication publish(const SessionEngine& core, Emit&& emit, Time now) {
        if (!compatible(core)) {
            NativePublication out{};
            out.controller_status = Status::incompatible;
            return out;
        }
        if (needs_snapshot_ || book_.status() != Status::ok)
            return block(core, emit, now, book_.status());
        if (now.value < last_now_.value || now.value < exchange_.value ||
            now.value - exchange_.value > config_.units.maximum_age.value) {
            invalidate(Status::stale);
            return block(core, emit, now, Status::stale);
        }
        last_now_ = now;
        if (!dirty_) {
            NativePublication out{};
            out.source_status = Status::duplicate;
            return out;
        }
        const auto quote = book_.quote(quote_sequence_ + 1, exchange_, now);
        if (!quote) {
            invalidate(quote.status);
            return block(core, emit, now, quote.status);
        }
        const auto density = m2_.evaluateDensity(density_plan_);
        if (!density.applied()) {
            invalidate(Status::invalid);
            return block(core, emit, now, Status::invalid);
        }
        const auto micro = dimensions_.micro_quote(m2_.features(), quote.value, {0}, {.2}, now);
        if (!micro) {
            invalidate(micro.status);
            return block(core, emit, now, micro.status);
        }
        if (analytic_exchange_.value != 0 &&
            exchange_.value - analytic_exchange_.value >
                static_cast<std::uint64_t>(config_.macro.reset_gap_ns)) {
            m3_->reset_session();
            observer_.reset();
            m5_.invalidate();
        }
        analytic_exchange_ = exchange_;
        const auto observed = observer_.observe(micro.value.state);
        if (observed != Status::ok) {
            invalidate(observed);
            return block(core, emit, now, observed);
        }
        const auto macro = m3_->on_tick(micro.value.state);
        dirty_ = false;
        ++quote_sequence_;
        Event observation{};
        observation.sequence = core.sequence() + 1;
        observation.available = now;
        observation.kind = EventKind::observation;
        observation.observation = quote.value;
        NativePublication out{};
        out.source_status = Status::ok;
        out.observation_published = true;
        out.outcome = emit(observation);
        if (out.outcome.status != Status::ok)
            return out;
        out.macro_ready = macro.status == macro_scale_bridge::EngineStatus::READY;
        out.sigma_annual = macro.sigma_realized;
        const auto proof = observer_.evidence(macro);
        if (!proof) {
            m5_.invalidate();
            auto blocked = block(core, emit, now, proof.status);
            blocked.observation_published = true;
            return blocked;
        }
        out.evidence = proof.value;
        const auto updated =
            m5_.update_verified(macro, micro.value, {m3_->config().trading_seconds_per_year},
                                proof.value, config_.window, now);
        if (!updated) {
            auto blocked = block(core, emit, now, updated.status);
            blocked.observation_published = true;
            blocked.macro_ready = out.macro_ready;
            blocked.evidence = proof.value;
            return blocked;
        }
        out.sigma_absolute = updated.conversion.value.macro_volatility;
        return control(core, emit, now, out);
    }
    template <class Emit>
    [[nodiscard]] NativePublication timer(const SessionEngine& core, Emit&& emit, Time now) {
        if (!compatible(core)) {
            NativePublication out{};
            out.controller_status = Status::incompatible;
            return out;
        }
        Event timer{};
        timer.sequence = core.sequence() + 1;
        timer.available = now;
        timer.kind = EventKind::timer;
        const auto outcome = emit(timer);
        if (!outcome.consumed || outcome.status != Status::ok) {
            NativePublication out{};
            out.outcome = outcome;
            return out;
        }
        last_now_ = now;
        if (needs_snapshot_ || now.value < exchange_.value ||
            now.value - exchange_.value > config_.units.maximum_age.value) {
            invalidate(Status::stale);
            return block(core, emit, now, Status::stale);
        }
        if (dirty_) {
            m5_.invalidate();
            return block(core, emit, now, Status::unavailable);
        }
        return control(core, emit, now, {});
    }
    [[nodiscard]] bool control_market_ready() const noexcept {
        return !needs_snapshot_ && !dirty_ && book_.status() == Status::ok;
    }
    [[nodiscard]] const NativeBookBridge<Capacity>& book() const noexcept {
        return book_;
    }
    [[nodiscard]] const kinetic::pipeline::KineticPipeline<Capacity>& m2() const noexcept {
        return m2_;
    }
};
} // namespace research
