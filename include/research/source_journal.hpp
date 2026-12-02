#pragma once
#include "research/journal.hpp"
#include "research/forecast_native.hpp"
#include "research/native_composer.hpp"
#include "research/outbox.hpp"
#include "research/risk_diagnostics.hpp"
#include "research/risk_producer.hpp"
#include "research/service.hpp"
namespace research {
inline constexpr std::uint32_t source_schema = 7;
struct SourceConfig final {
    PipelineConfig account{};
    NativeComposerConfig native{};
    ServicePolicy service{};
    risk_producer::Config risk_producer{};
    native_forecast::Config forecast{};
};
enum class SourceKind : std::uint8_t {
    snapshot = 1,
    batch = 2,
    timer = 3,
    action = 4,
    transition = 5,
    service = 6,
    clocked_snapshot = 7,
    clocked_batch = 8,
    clocked_action = 9,
    dispatch = 10,
    risk_restart = 11,
    risk_sample = 12
};
struct SourceInput final {
    std::uint64_t sequence{};
    Time available{};
    SourceKind kind{SourceKind::timer};
    Time observed{};
    NativeSnapshot<64> snapshot{};
    std::uint16_t count{};
    bool publish{};
    std::array<core::InterpretationEvent, 64> events{};
    Event action{};
    EpochRequest epoch{};
    NativeComposerConfig next_native{};
    ServiceCommand service{};
    ClockEnvelope clock{};
    DispatchRecord dispatch{};
    Time risk_interval_begin{};
    Quantity risk_interval_volume{};
    bool risk_volume_complete{};
};
struct SourceBytes final {
    std::array<std::byte, 16384> bytes{};
    std::size_t size{};
    [[nodiscard]] std::span<const std::byte> view() const noexcept {
        return {bytes.data(), size};
    }
};
[[nodiscard]] Result<SourceBytes> encode_source_config(const SourceConfig&) noexcept;
[[nodiscard]] Result<SourceConfig> decode_source_config(std::span<const std::byte>) noexcept;
[[nodiscard]] Result<SourceBytes> encode_source_input(const SourceInput&) noexcept;
[[nodiscard]] Result<SourceInput> decode_source_input(std::span<const std::byte>) noexcept;
// Source WAL is committed before touching producers or emitting account events.
// Whole inputs, including declared batch boundaries, are the recovery unit.
class SourceJournal final {
    int fd_{-1};
    std::uint64_t offset_{}, header_{}, chain_{}, sequence_{};
    Time now_{};
    SourceConfig config_{};
    RecoveryInfo recovery_{};
    bool poisoned_{};
    SourceJournal(const std::filesystem::path&, const SourceConfig*, TailPolicy);

  public:
    ~SourceJournal();
    SourceJournal(const SourceJournal&) = delete;
    SourceJournal& operator=(const SourceJournal&) = delete;
    [[nodiscard]] static std::unique_ptr<SourceJournal> create(const std::filesystem::path&,
                                                               const SourceConfig&);
    [[nodiscard]] static std::unique_ptr<SourceJournal> open(const std::filesystem::path&,
                                                             TailPolicy = TailPolicy::reject);
    void append(const SourceInput&);
    [[nodiscard]] Result<SourceInput> read(std::uint64_t& cursor) const;
    [[nodiscard]] const SourceConfig& config() const noexcept {
        return config_;
    }
    [[nodiscard]] const RecoveryInfo& recovery() const noexcept {
        return recovery_;
    }
    [[nodiscard]] std::uint64_t sequence() const noexcept {
        return sequence_;
    }
    [[nodiscard]] Time now() const noexcept {
        return now_;
    }
};
struct SourceOutcome final {
    Status source_status{Status::ok};
    std::uint64_t outputs{};
};
// Read-only snapshot for controllers. Permission is for a new intent, not a
// durable acknowledgement and not authorization to bypass dispatch's fresh
// check.
struct AdmissionState final {
    SafetyState account{};
    Permission intent{};
    Time increase_until{}, reduce_until{};
    OutboxView transport{};
    ServicePhase service{ServicePhase::stopped};
    bool requires_boot{};
};
// No fixture/generator dependency. This class consumes recorded native exports.
class RecordedRuntime final {
    std::unique_ptr<NativeComposer<>> native_;
    NativeComposerConfig config_{};
    ServiceState service_;
    OutboxBook outbox_{};
    std::array<char, 16> economic_symbol_{};
    bool symbol_known_{}, awaiting_epoch_snapshot_{};
    std::unique_ptr<risk_producer::Producer> risk_producer_;
    risk_diagnostics::Monitor risk_monitor_;
    std::unique_ptr<native_forecast::Producer> forecast_;

    template <class Core, class Emit, class Withdraw>
    [[nodiscard]] SourceOutcome apply_dispatch(const SourceInput&, Core&&, Emit&&, Withdraw&&);

  public:
    explicit RecordedRuntime(const SourceConfig& c)
        : native_(std::make_unique<NativeComposer<>>(c.native)), config_(c.native),
          service_(c.service), risk_monitor_(c.risk_producer, c.account.risk_control.source) {
        if (risk_producer::validate(c.risk_producer, c.account) != Status::ok)
            throw std::invalid_argument("Invalid source risk producer");
        if (c.risk_producer.enabled)
            risk_producer_ = std::make_unique<risk_producer::Producer>(
                c.risk_producer, c.account.risk_control.source);
        if (native_forecast::validate(c.forecast, c.account) != Status::ok)
            throw std::invalid_argument("Invalid source Forecast producer");
        if (c.forecast.enabled && (c.account.identity != c.native.bridge.destination ||
                                   c.account.published_forecast.tick != c.native.bridge.tick_size))
            throw std::invalid_argument("Native Forecast grid mismatch");
        if (c.forecast.enabled)
            forecast_ = std::make_unique<native_forecast::Producer>(c.forecast, c.account);
        if (!valid_service_policy(c.service) ||
            (c.service.required &&
             (!c.account.native_control.required || !c.native.units.shared_monotonic_ns)) ||
            (c.service.require_outbox &&
             (!c.account.capital.enabled || c.account.accounting.reconciliation_source == 0)))
            throw std::invalid_argument("Invalid source service policy");
    }
    [[nodiscard]] risk_diagnostics::State
    risk_producer_state(const SessionEngine& core, bool requires_boot = false,
                        bool poisoned = false) const noexcept {
        risk_diagnostics::Context c{};
        c.account_time = core.now();
        c.asof = risk_monitor_.asof(c.account_time);
        c.account_sequence = core.sequence();
        c.account_digest = core.digest();
        c.account_model_status = core.last_outcome().risk_status;
        c.account_fault = core.risk_fault();
        const auto h = core.risk_publications();
        c.publication_version = h.newest;
        c.history_oldest = h.oldest;
        c.history_forgotten = h.forgotten_through;
        c.history_retained = h.retained;
        c.history_policy = h.policy;
        c.history_exhausted = h.exhausted;
        c.service = service_.view().phase;
        c.service_required = service_.policy().required;
        c.requires_boot = requires_boot;
        c.poisoned = poisoned;
        return risk_monitor_.read(risk_producer_ ? risk_producer_->read(c.asof)
                                                 : risk_estimator::Estimate{},
                                  c, risk_producer_ && risk_producer_->requires_restart());
    }
    [[nodiscard]] const native_forecast::State* forecast_state() const noexcept {
        return forecast_ ? &forecast_->state() : nullptr;
    }
    [[nodiscard]] bool forecast_market_ready() const noexcept {
        return !forecast_ || (!forecast_->state().snapshot_required && control_market_ready());
    }
    [[nodiscard]] bool control_market_ready() const noexcept {
        return !awaiting_epoch_snapshot_ && native_->control_market_ready();
    }
    [[nodiscard]] Status intent_clock_status(const ClockEnvelope& clock, Time now) const noexcept {
        if (!service_.policy().required)
            return Status::unsupported;
        if (clock.count)
            return Status::invalid;
        const auto status = service_.clock_header(clock, now);
        if (status != Status::ok)
            return status;
        if (clock.received.value <= service_.view().fence.value)
            return Status::stale;
        return service_.view().phase == ServicePhase::admitted ? Status::ok : Status::unavailable;
    }
    [[nodiscard]] const ServiceView& service() const noexcept {
        return service_.view();
    }
    [[nodiscard]] const OutboxBook& outbox() const noexcept {
        return outbox_;
    }
    [[nodiscard]] AdmissionState admission(const SessionEngine& core, Time now,
                                           bool requires_boot = false) const noexcept {
        AdmissionState a{};
        a.account = core.safety(now);
        a.intent = a.account.permission;
        a.increase_until = {std::min(a.account.soft_until.value, a.account.dependency_until.value)};
        a.reduce_until = a.account.hold_until;
        if (service_.policy().required) {
            a.increase_until.value =
                std::min(a.increase_until.value, service_.view().calibration.valid_until.value);
            a.reduce_until.value =
                std::min(a.reduce_until.value, service_.view().calibration.valid_until.value);
        }
        a.transport = outbox_.view();
        a.service = service_.view().phase;
        a.requires_boot = requires_boot;
        const auto deny = [&](SafetyCause cause, Status reason) {
            a.account.causes |= static_cast<std::uint32_t>(cause);
            a.intent = {OperationalState::suspended, reason, false, false};
        };
        if (service_.policy().required &&
            (a.service != ServicePhase::admitted ||
             now.value > service_.view().calibration.valid_until.value))
            deny(SafetyCause::service, Status::unavailable);
        if (service_.policy().require_outbox &&
            (a.transport.prepared != 0 || a.transport.uncertain != 0 ||
             a.transport.contradictions != 0))
            deny(SafetyCause::transport, Status::unavailable);
        if ((a.account.causes & static_cast<std::uint32_t>(SafetyCause::target)) != 0)
            deny(SafetyCause::target, Status::unavailable);
        if (service_.policy().require_outbox && a.account.quote_known &&
            now.value > a.reduce_until.value)
            deny(SafetyCause::quote, Status::stale);
        if (!forecast_market_ready())
            deny(SafetyCause::quote, Status::unavailable);
        if (requires_boot)
            deny(SafetyCause::boot, Status::unavailable);
        return a;
    }
    [[nodiscard]] Result<Time> next_wakeup(Time now) const noexcept {
        return service_.policy().required ? service_.next_wakeup(now)
                                          : Result<Time>{{}, Status::unavailable};
    }
    template <class Core, class Emit>
    [[nodiscard]] SourceOutcome apply(const SourceInput& input, Core&& core, Emit&& sink) {
        native_features::Ignore observer;
        return apply_observed(input, core, sink, observer);
    }
    // Offline observation only: callbacks cannot authorize or alter account events.
    template <class Core, class Emit, class Observer>
    [[nodiscard]] SourceOutcome apply_observed(const SourceInput& input, Core&& core, Emit&& sink,
                                                Observer& observer) {
        static_assert(noexcept(observer.invalidate(input.sequence, input.available)));
        static_assert(noexcept(observer.snapshot(input.sequence, input.available)));
        static_assert(noexcept(observer.observe(input.sequence, std::uint64_t{}, Observation{}, input.available)));
        if (risk_producer_)
            risk_monitor_.begin({input.sequence, core().sequence(), input.available,
                                 static_cast<std::uint8_t>(input.kind)});
        const auto result = apply_input(input, core, sink, observer);
        if (risk_producer_)
            risk_monitor_.finish({input.sequence, core().sequence(), input.available,
                                  static_cast<std::uint8_t>(input.kind)},
                                 result.source_status, result.outputs,
                                 service_.policy().required &&
                                     service_.view().phase != ServicePhase::admitted);
        return result;
    }

  private:
    template <class Core, class Emit, class Observer>
    [[nodiscard]] SourceOutcome apply_input(const SourceInput& input, Core&& core, Emit&& sink,
                                           Observer& observer) {
        SourceOutcome result{};
        const auto emit = [&](const Event& original) {
            auto e = original;
            if (service_.policy().required && service_.view().phase != ServicePhase::admitted &&
                e.kind == EventKind::native_control && e.native.status == Status::ok) {
                e.native.status = Status::unavailable;
                e.native.maximum_delta = {};
                e.native.valid_until = e.available;
            }
            auto out = sink(e);
            if (!out.consumed)
                throw JournalError(JournalFailure::poisoned, "Unconsumed source output");
            ++result.outputs;
            if (e.kind == EventKind::observation) {
                // A valid quote can be accepted while its derived decision is
                // unavailable (e.g. C02 warming up). Use authoritative event
                // acceptance, not the downstream control result, for data.
                if (core().observation_event_sequence() != e.sequence)
                    observer.invalidate(input.sequence, input.available);
                else
                    observer.observe(input.sequence, e.sequence, e.observation, e.available);
            }
            if (forecast_ && e.kind == EventKind::observation) {
                if (out.status != Status::ok) {
                    forecast_->invalidate();
                    return out;
                }
                Event publication{};
                publication.kind = EventKind::forecast;
                publication.sequence = core().sequence() + 1;
                publication.available = e.available;
                publication.forecast = forecast_->observe(e.observation, e.available, e.sequence);
                out = sink(publication);
                if (!out.consumed)
                    throw JournalError(JournalFailure::poisoned, "Unconsumed Forecast output");
                ++result.outputs;
            }
            return out;
        };
        const auto withdraw = [&](Status reason) {
            Event e{};
            e.sequence = core().sequence() + 1;
            e.available = input.available;
            e.kind = EventKind::native_control;
            e.native = {core().native_counter() + 1,
                        core().config().native_control.source,
                        core().config().identity,
                        core().sequence(),
                        0,
                        0,
                        input.available,
                        {},
                        reason,
                        core().config().tracking.mode == Mode::parent_execution
                            ? core().parent().mandate.id
                            : 0};
            (void)emit(e);
            return SourceOutcome{reason, result.outputs};
        };
        if ((input.kind == SourceKind::batch || input.kind == SourceKind::clocked_batch) &&
            (input.count == 0 || input.count > input.events.size()))
            return withdraw(Status::invalid);
        if (input.clock.count > input.clock.raw_source.size())
            return withdraw(Status::invalid);
        const bool risk_input =
            input.kind == SourceKind::risk_restart || input.kind == SourceKind::risk_sample;
        const bool guarded = service_.policy().required;
        const auto risk_barrier = [&](risk_diagnostics::Barrier barrier, Status reason) {
            if (!risk_producer_)
                return;
            const auto proposal =
                risk_producer_->invalidate(input.available, core().last_outcome().risk_version);
            Event e{};
            e.sequence = core().sequence() + 1;
            e.available = input.available;
            e.kind = EventKind::risk_update;
            e.risk_update = proposal.update;
            const auto out = emit(e);
            risk_monitor_.observe(risk_diagnostics::Action::barrier, barrier, reason, proposal,
                                  {input.sequence, e.sequence, input.available,
                                   static_cast<std::uint8_t>(input.kind)},
                                  out.status, out.risk_version);
        };
        const auto deny = [&](Status reason) {
            observer.invalidate(input.sequence, input.available);
            if (forecast_)
                forecast_->invalidate();
            risk_barrier(risk_diagnostics::Barrier::service, reason);
            service_.fault(reason, input.available);
            return withdraw(reason);
        };
        if (input.kind == SourceKind::service) {
            if (!guarded)
                return withdraw(Status::unsupported);
            const auto transport = outbox_.view();
            if (service_.policy().require_outbox && input.service.kind == ServiceKind::resume &&
                (transport.prepared != 0 || transport.uncertain != 0 ||
                 transport.contradictions != 0))
                return deny(Status::unavailable);
            const auto status = service_.command(input.service, input.available);
            if (status == Status::ok && input.service.kind == ServiceKind::boot) {
                risk_barrier(risk_diagnostics::Barrier::boot, Status::unavailable);
                outbox_.restart();
                observer.invalidate(input.sequence, input.available);
                if (forecast_)
                    forecast_->invalidate();
            }
            (void)withdraw(status == Status::ok ? Status::unavailable : status);
            result.source_status = status;
            return result;
        }
        if (input.kind == SourceKind::dispatch) {
            return apply_dispatch(input, core, emit, withdraw);
        }
        if (guarded) {
            (void)service_.expire(input.available);
            if (input.kind == SourceKind::snapshot || input.kind == SourceKind::batch)
                return deny(Status::incompatible);
            if (input.kind == SourceKind::clocked_snapshot ||
                input.kind == SourceKind::clocked_batch ||
                input.kind == SourceKind::clocked_action || risk_input) {
                if ((input.kind == SourceKind::clocked_action || risk_input) &&
                    input.clock.count != 0)
                    return deny(Status::invalid);
                const auto h = service_.clock_header(input.clock, input.available);
                // Facts remain bookable even with expired/adversarial market metadata.
                const bool intent = input.action.kind == EventKind::submit ||
                                    input.action.kind == EventKind::parent_start ||
                                    input.action.kind == EventKind::cost_update ||
                                    input.action.kind == EventKind::risk_update;
                if (((input.kind == SourceKind::clocked_action && intent) || risk_input) &&
                    input.clock.received.value <= service_.view().fence.value)
                    return deny(Status::stale);
                if (h != Status::ok &&
                    (input.kind != SourceKind::clocked_action || intent || risk_input))
                    return deny(h);
                if (h != Status::ok) {
                    service_.fault(h, input.available);
                    (void)withdraw(h);
                }
            }
            if (input.kind == SourceKind::clocked_snapshot) {
                if (input.clock.count != 1)
                    return deny(Status::invalid);
                const auto t =
                    service_.normalize(input.clock.raw_source[0], input.clock, input.available);
                if (!t || t.value != input.observed)
                    return deny(t ? Status::incompatible : t.status);
                if (input.observed.value <= service_.view().fence.value)
                    return deny(Status::stale);
            } else if (input.kind == SourceKind::clocked_batch) {
                if (!service_.view().snapshot || service_.view().phase == ServicePhase::suspended)
                    return deny(Status::unavailable);
                if (input.clock.count != input.count)
                    return deny(Status::invalid);
                for (std::size_t j = 0; j < input.count; ++j) {
                    const auto& e = input.events[j];
                    if (e.record_type == static_cast<std::uint8_t>(
                                             core::InterpretationRecordType::NormalizedEvent)) {
                        const auto t = service_.normalize(input.clock.raw_source[j], input.clock,
                                                          input.available);
                        if (!t || t.value.value != e.exchange_timestamp ||
                            e.receive_timestamp > input.clock.received.value)
                            return deny(t ? Status::incompatible : t.status);
                    } else if (input.clock.raw_source[j].value != 0)
                        return deny(Status::invalid);
                }
            } else if (input.kind == SourceKind::transition &&
                       service_.view().phase != ServicePhase::admitted)
                return withdraw(Status::unavailable);
        } else if (input.kind == SourceKind::clocked_snapshot ||
                   input.kind == SourceKind::clocked_batch ||
                   input.kind == SourceKind::clocked_action)
            return withdraw(Status::unsupported);
        if (risk_input) {
            if (!risk_producer_)
                return withdraw(Status::unsupported);
            if (guarded && service_.view().phase != ServicePhase::admitted)
                return deny(Status::unavailable);
            const auto* quote = core().observation();
            const auto observation = quote ? *quote : Observation{};
            const auto version = core().last_outcome().risk_version;
            const auto proposal =
                input.kind == SourceKind::risk_restart
                    ? risk_producer_->restart(observation, input.available, version)
                    : risk_producer_->sample({observation, input.risk_interval_begin,
                                              input.risk_interval_volume,
                                              input.risk_volume_complete},
                                             input.available, version);
            Event e{};
            e.sequence = core().sequence() + 1;
            e.available = input.available;
            e.kind = proposal.publish ? EventKind::risk_update : EventKind::timer;
            e.risk_update = proposal.update;
            const auto out = emit(e);
            risk_monitor_.observe(input.kind == SourceKind::risk_restart
                                      ? risk_diagnostics::Action::restart
                                      : risk_diagnostics::Action::sample,
                                  risk_diagnostics::Barrier::none, Status::ok, proposal,
                                  {input.sequence, e.sequence, input.available,
                                   static_cast<std::uint8_t>(input.kind)},
                                  out.status, out.risk_version);
            result.source_status = proposal.ingest != Status::ok ? proposal.ingest
                                   : proposal.estimate.status != Status::ok
                                       ? proposal.estimate.status
                                       : out.status;
            return result;
        }
        // One authority owns publications in automatic mode. Epoch changes
        // require a new source configuration/window, never an implicit reset.
        if ((forecast_ && input.kind == SourceKind::transition) || (risk_producer_ &&
            (input.kind == SourceKind::transition ||
             ((input.kind == SourceKind::action || input.kind == SourceKind::clocked_action) &&
              input.action.kind == EventKind::risk_update))))
            return withdraw(Status::incompatible);
        switch (input.kind) {
        case SourceKind::transition: {
            const auto& c = input.next_native;
            if (c.bridge.destination != input.epoch.next || c.units.identity != input.epoch.next ||
                c.control_source != core().config().native_control.source ||
                c.action_step != core().config().native_control.minimum_interval ||
                c.units.experiment != config_.units.experiment ||
                c.units.year != config_.units.year)
                return withdraw(Status::incompatible);
            std::unique_ptr<NativeComposer<>> candidate;
            try {
                candidate = std::make_unique<NativeComposer<>>(c);
            } catch (const std::invalid_argument&) {
                return withdraw(Status::invalid);
            }
            Event e{};
            e.sequence = core().sequence() + 1;
            e.available = input.available;
            e.kind = EventKind::epoch_begin;
            e.epoch = input.epoch;
            const auto out = emit(e);
            result.source_status = out.status;
            if (out.status == Status::ok) {
                observer.invalidate(input.sequence, input.available);
                native_ = std::move(candidate);
                config_ = c;
                awaiting_epoch_snapshot_ = true;
                if (guarded)
                    service_.fault(Status::unavailable, input.available);
            } else if (out.status != Status::duplicate)
                return withdraw(out.status);
            break;
        }
        case SourceKind::clocked_snapshot:
        case SourceKind::snapshot:
            observer.invalidate(input.sequence, input.available);
            if (forecast_)
                forecast_->invalidate();
            risk_barrier(risk_diagnostics::Barrier::snapshot, Status::unavailable);
            if ((awaiting_epoch_snapshot_ || guarded) && symbol_known_ &&
                input.snapshot.instrument.symbol != economic_symbol_)
                return guarded ? deny(Status::incompatible) : withdraw(Status::incompatible);
            result.source_status = native_->bootstrap_checked(input.snapshot, input.observed,
                                                              input.available, core(), emit);
            if (result.source_status == Status::ok) {
                if (!symbol_known_) {
                    economic_symbol_ = input.snapshot.instrument.symbol;
                    symbol_known_ = true;
                }
                awaiting_epoch_snapshot_ = false;
                observer.snapshot(input.sequence, input.available);
                if (forecast_)
                    forecast_->snapshot();
                if (guarded)
                    result.source_status = service_.snapshot(input.observed, input.available);
            }
            if (guarded && result.source_status != Status::ok)
                service_.fault(result.source_status, input.available);
            break;
        case SourceKind::clocked_batch:
        case SourceKind::batch:
            for (std::size_t i = 0; i < input.count; ++i) {
                result.source_status =
                    native_->ingest_checked(input.events[i], input.available, core(), emit);
                if (result.source_status != Status::ok)
                    break;
            }
            if (result.source_status == Status::ok && input.publish) {
                const auto p = native_->publish(core(), emit, input.available);
                result.source_status = p.source_status;
            }
            if (native_->book().status() != Status::ok) {
                observer.invalidate(input.sequence, input.available);
                if (forecast_)
                    forecast_->invalidate();
            }
            if (guarded && result.source_status != Status::ok)
                service_.fault(result.source_status, input.available);
            break;
        case SourceKind::timer:
            if (guarded && service_.view().phase != ServicePhase::admitted) {
                Event timer{};
                timer.sequence = core().sequence() + 1;
                timer.available = input.available;
                timer.kind = EventKind::timer;
                (void)emit(timer);
                return withdraw(service_.view().reason == Status::ok ? Status::unavailable
                                                                     : service_.view().reason);
            }
            result.source_status = native_->timer(core(), emit, input.available).source_status;
            if (guarded && native_->book().status() != Status::ok)
                service_.fault(native_->book().status(), input.available);
            break;
        case SourceKind::clocked_action:
        case SourceKind::action: {
            auto e = input.action;
            e.available = input.available;
            if (service_.policy().require_outbox &&
                (e.kind == EventKind::transmitted || e.kind == EventKind::cancel_transmitted ||
                 (e.kind == EventKind::order_closure && e.closure.id >= (UINT64_C(1) << 63))))
                return deny(Status::incompatible);
            if (e.kind == EventKind::observation || e.kind == EventKind::native_control ||
                e.kind == EventKind::epoch_begin || e.kind == EventKind::forecast)
                throw JournalError(JournalFailure::incompatible,
                                   "Source action cannot impersonate native output");
            if (guarded && (e.kind == EventKind::submit || e.kind == EventKind::parent_start ||
                            e.kind == EventKind::cost_update || e.kind == EventKind::risk_update)) {
                const bool parent_preparation = e.kind == EventKind::parent_start &&
                                                service_.view().phase == ServicePhase::preparing &&
                                                service_.view().snapshot;
                if (input.kind != SourceKind::clocked_action ||
                    (service_.view().phase != ServicePhase::admitted && !parent_preparation)) {
                    (void)withdraw(Status::unavailable);
                    result.source_status = Status::unavailable;
                    return result;
                }
            } else if (guarded && service_.view().phase != ServicePhase::admitted)
                (void)withdraw(service_.view().reason == Status::ok ? Status::unavailable
                                                                    : service_.view().reason);
            if (forecast_ && e.kind == EventKind::submit && !forecast_market_ready())
                return withdraw(Status::unavailable);
            e.sequence = core().sequence() + 1;
            const auto out = emit(e);
            if (service_.policy().require_outbox && outbox_.observe(e, out.status))
                (void)deny(Status::conflict);
            if (guarded)
                result.source_status = out.status;
            break;
        }
        case SourceKind::risk_restart:
        case SourceKind::risk_sample:
        case SourceKind::dispatch:
        case SourceKind::service:
            break; // handled before dispatch
        }
        return result;
    }
};
// Recover both journals under their locks. Regenerate each producer output;
// compare existing account events byte-for-byte and append only missing ones.
// Any exception poisons the coordinator: destroy it and reopen both journals.
class DurableRecordedRuntime final {
    std::unique_ptr<SourceJournal> source_;
    std::unique_ptr<DurableSession> account_;
    std::unique_ptr<RecordedRuntime> runtime_;
    bool poisoned_{}, requires_boot_{};
    DurableRecordedRuntime() = default;

  public:
    [[nodiscard]] static std::unique_ptr<DurableRecordedRuntime>
    create(const std::filesystem::path&, const std::filesystem::path&, const SourceConfig&);
    [[nodiscard]] static std::unique_ptr<DurableRecordedRuntime>
    open(const std::filesystem::path&, const std::filesystem::path&,
         TailPolicy = TailPolicy::reject);
    [[nodiscard]] SourceOutcome append(SourceInput);
    [[nodiscard]] const SourceConfig& config() const noexcept {
        return source_->config();
    }
    [[nodiscard]] const ServiceView& service() const noexcept {
        return runtime_->service();
    }
    [[nodiscard]] const OutboxBook& outbox() const noexcept {
        return runtime_->outbox();
    }
    [[nodiscard]] bool forecast_market_ready() const noexcept {
        return runtime_->forecast_market_ready();
    }
    [[nodiscard]] const native_forecast::State* forecast_state() const noexcept {
        return runtime_->forecast_state();
    }
    [[nodiscard]] AdmissionState recorded_admission(Time now) const noexcept {
        return runtime_->admission(engine(), now);
    }
    [[nodiscard]] AdmissionState admission(Time now) const noexcept {
        return runtime_->admission(engine(), now, requires_boot_);
    }
    [[nodiscard]] risk_diagnostics::State recorded_risk_producer_state() const noexcept {
        return runtime_->risk_producer_state(engine());
    }
    [[nodiscard]] risk_diagnostics::State risk_producer_state() const noexcept {
        return runtime_->risk_producer_state(engine(), requires_boot_, poisoned_);
    }
    [[nodiscard]] bool control_market_ready() const noexcept {
        return runtime_->control_market_ready();
    }
    [[nodiscard]] Status intent_clock_status(const ClockEnvelope& clock, Time now) const noexcept {
        return runtime_->intent_clock_status(clock, now);
    }
    [[nodiscard]] bool poisoned() const noexcept {
        return poisoned_;
    }
    [[nodiscard]] Time source_time() const noexcept {
        return source_->now();
    }
    [[nodiscard]] bool requires_boot() const noexcept {
        return requires_boot_;
    }
    [[nodiscard]] Result<Time> next_wakeup() const noexcept {
        auto result = engine().next_wakeup();
        const auto cal = runtime_->next_wakeup(engine().now());
        if (cal && (!result || cal.value.value < result.value.value))
            result = cal;
        return result;
    }
    [[nodiscard]] const SessionEngine& engine() const noexcept {
        return account_->engine();
    }
    [[nodiscard]] std::uint64_t input_sequence() const noexcept {
        return source_->sequence();
    }
};
} // namespace research

#include "research/outbox_runtime.hpp"
