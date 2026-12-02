#pragma once
#include "research/outbox_dispatch.hpp"
#include "research/source_journal.hpp"
#include "research/wakeup.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
namespace research {
// MPSC, one consumer. A rejected offer retains caller ownership. Accepted means
// volatile admission; only the consumer's WAL receipt is a durable acknowledgement.
template <std::size_t Capacity> class BoundedInbox final {
    static_assert(Capacity > 0);
    std::array<SourceBytes, Capacity> slots_{};
    std::size_t head_{}, size_{};
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool stopped_{}, loss_latched_{};
    Status fault_{Status::ok};
    std::uint64_t rejections_{};

  public:
    [[nodiscard]] Status offer(const SourceInput& input) {
        if (input.kind == SourceKind::service || input.kind == SourceKind::timer ||
            input.kind == SourceKind::transition || input.kind == SourceKind::dispatch)
            return Status::unsupported;
        const auto wire = encode_source_input(input);
        if (!wire) {
            std::lock_guard lock(mutex_);
            if (!loss_latched_)
                fault_ = wire.status;
            loss_latched_ = true;
            if (rejections_ != UINT64_MAX)
                ++rejections_;
            changed_.notify_one();
            return wire.status;
        }
        std::lock_guard lock(mutex_);
        if (stopped_)
            return Status::wrong_state;
        if (size_ == Capacity) {
            if (!loss_latched_)
                fault_ = Status::capacity;
            loss_latched_ = true;
            if (rejections_ != UINT64_MAX)
                ++rejections_;
            changed_.notify_one();
            return Status::capacity;
        }
        auto& slot = slots_[(head_ + size_) % Capacity];
        slot.size = wire.value.size;
        std::copy(wire.value.view().begin(), wire.value.view().end(), slot.bytes.begin());
        ++size_;
        changed_.notify_one();
        return Status::ok;
    }
    [[nodiscard]] bool pop(SourceBytes& out, bool block_on_notice = false) {
        std::lock_guard lock(mutex_);
        if (size_ == 0 || (block_on_notice && fault_ != Status::ok))
            return false;
        const auto& slot = slots_[head_];
        out.size = slot.size;
        std::copy(slot.view().begin(), slot.view().end(), out.bytes.begin());
        head_ = (head_ + 1) % Capacity;
        --size_;
        return true;
    }
    [[nodiscard]] Status take_fault() {
        std::lock_guard lock(mutex_);
        const auto f = fault_;
        fault_ = Status::ok;
        return f;
    }
    [[nodiscard]] bool loss_latched() const {
        std::lock_guard lock(mutex_);
        return loss_latched_;
    }
    [[nodiscard]] bool clear_loss_if_empty() {
        std::lock_guard lock(mutex_);
        if (size_ != 0)
            return false;
        loss_latched_ = false;
        fault_ = Status::ok;
        return true;
    }
    void stop() {
        std::lock_guard lock(mutex_);
        stopped_ = true;
        changed_.notify_one();
    }
    [[nodiscard]] bool stopped() const {
        std::lock_guard lock(mutex_);
        return stopped_;
    }
    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(mutex_);
        return size_;
    }
    [[nodiscard]] std::uint64_t rejections() const {
        std::lock_guard lock(mutex_);
        return rejections_;
    }
    void wait(Duration maximum) {
        std::unique_lock lock(mutex_);
        const auto bounded = std::min(maximum.value, static_cast<std::uint64_t>(INT64_MAX));
        (void)changed_.wait_for(lock, std::chrono::nanoseconds(bounded),
                                [&] { return size_ != 0 || stopped_ || fault_ != Status::ok; });
    }
};
struct IngressStep final {
    Wakeup wake{};
    SourceOutcome outcome{};
    bool dequeued{}, queue_fault{}, ingress_blocked{};
    std::size_t depth{};
    std::uint64_t durable_input_sequence{}, durable_account_sequence{};
};
// The owning application supplies a fresh unique boot and an explicitly declared logical
// origin in the account domain. It must not infer elapsed downtime from a new
// steady_clock epoch. Service commands and poll are consumer-only operations.
template <std::size_t Capacity = 64> class IngressService final {
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<DurableRecordedRuntime> runtime_;
    BoundedInbox<Capacity> inbox_;
    MonotonicTimeline timeline_;
    WakeupPump pump_;
    Time origin_{};
    Clock::time_point anchor_{Clock::now()};
    bool stopped_committed_{}, poisoned_{};
    IngressService(std::unique_ptr<DurableRecordedRuntime> runtime, Time origin)
        : runtime_(std::move(runtime)), timeline_({0}, origin),
          pump_({0}, origin, runtime_->config().service.heartbeat), origin_(origin) {}
    [[nodiscard]] SourceOutcome administrative(ServiceCommand command, Time now) {
        command.id = runtime_->service().command + 1;
        command.authority = runtime_->config().service.authority;
        if (command.kind != ServiceKind::boot)
            command.boot = runtime_->service().boot;
        SourceInput i{};
        i.kind = SourceKind::service;
        i.available = now;
        i.service = command;
        return runtime_->append(i);
    }
    [[nodiscard]] SourceOutcome fault(Status reason, Time now) {
        ServiceCommand c{};
        c.kind = ServiceKind::fault;
        c.reason = reason;
        return administrative(c, now);
    }

    [[nodiscard]] Time administrative_time(Time raw) {
        const auto t = timeline_.sample(raw);
        if (t)
            return t.value;
        try {
            (void)fault(t.status, runtime_->engine().now());
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
        poisoned_ = true;
        inbox_.stop();
        throw JournalError(JournalFailure::incompatible, "Administrative monotonic clock fault");
    }

  public:
    [[nodiscard]] static std::unique_ptr<IngressService>
    start(std::unique_ptr<DurableRecordedRuntime> runtime, std::uint64_t boot,
          Time logical_origin) {
        if (!runtime->config().service.required ||
            logical_origin.value < runtime->engine().now().value)
            throw std::invalid_argument("Explicit service clock origin required");
        ServiceCommand c{};
        c.kind = ServiceKind::boot;
        c.id = runtime->service().command + 1;
        c.authority = runtime->config().service.authority;
        c.boot = boot;
        c.expected_boot = runtime->service().boot;
        SourceInput input{};
        input.kind = SourceKind::service;
        input.available = logical_origin;
        input.service = c;
        if (runtime->append(input).source_status != Status::ok)
            throw JournalError(JournalFailure::incompatible, "New service boot rejected");
        return std::unique_ptr<IngressService>(
            new IngressService(std::move(runtime), logical_origin));
    }
    [[nodiscard]] Status offer(const SourceInput& input) {
        return inbox_.offer(input);
    }
    void request_stop() {
        inbox_.stop();
    }
    [[nodiscard]] Time raw_now() const {
        const auto ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - anchor_).count();
        if (ns < 0)
            throw std::runtime_error("Host monotonic clock regressed");
        return {static_cast<std::uint64_t>(ns)};
    }
    [[nodiscard]] Result<Time> logical_time(Time raw) const noexcept {
        if (raw.value > UINT64_MAX - origin_.value)
            return {{}, Status::overflow};
        return {{origin_.value + raw.value}, Status::ok};
    }
    [[nodiscard]] SourceOutcome configure(const ClockCalibration& calibration, Time raw) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        if (inbox_.stopped())
            return {Status::wrong_state, 0};
        const auto now = administrative_time(raw);
        ServiceCommand c{};
        c.kind = ServiceKind::calibration;
        c.calibration = calibration;
        try {
            return administrative(c, now);
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    [[nodiscard]] SourceOutcome resume(Time raw) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        if (inbox_.stopped())
            return {Status::wrong_state, 0};
        if (inbox_.size() != 0)
            return {Status::unavailable, 0};
        const auto now = administrative_time(raw);
        ServiceCommand c{};
        c.kind = ServiceKind::resume;
        try {
            const auto result = administrative(c, now);
            if (result.source_status == Status::ok && !inbox_.clear_loss_if_empty()) {
                const auto blocked = fault(Status::capacity, now);
                return {Status::unavailable, result.outputs + blocked.outputs};
            }
            return result;
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    [[nodiscard]] IngressStep poll(Time raw) {
        return poll_with_clock([&] { return raw; });
    }
    template <class ReadClock> [[nodiscard]] IngressStep poll_with_clock(ReadClock&& read_clock) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        const auto sample = [&]() {
            Time raw{};
            try {
                raw = read_clock();
            } catch (...) {
                (void)fault(Status::invalid, runtime_->engine().now());
                throw;
            }
            const auto now = timeline_.sample(raw);
            if (!now) {
                (void)fault(now.status, runtime_->engine().now());
                throw JournalError(JournalFailure::incompatible, "Ingress monotonic clock fault");
            }
            return std::pair{raw, now.value};
        };
        try {
            auto sampled = sample();
            IngressStep step{};
            const auto queue_fault = inbox_.take_fault();
            if (queue_fault != Status::ok) {
                step.queue_fault = true;
                (void)fault(queue_fault, sampled.second);
            }
            if (inbox_.stopped() && !stopped_committed_) {
                (void)fault(Status::unavailable, sampled.second);
                stopped_committed_ = true;
            }
            const auto timer_sink = [&](Time t) {
                SourceInput i{};
                i.kind = SourceKind::timer;
                i.available = t;
                (void)runtime_->append(i);
            };
            sampled = sample(); // administrative WAL operations can block
            step.wake =
                pump_.poll(sampled.first, runtime_->engine(), timer_sink, runtime_->next_wakeup());
            if (step.wake.status != Status::ok)
                throw JournalError(JournalFailure::incompatible, "Ingress wakeup fault");
            SourceBytes bytes{};
            sampled = sample(); // recheck availability age after the timer WAL
            if (inbox_.pop(bytes, true)) {
                const auto decoded = decode_source_input(bytes.view());
                if (!decoded)
                    throw JournalError(JournalFailure::corrupt, "Inbox canonical frame");
                auto input = decoded.value;
                input.sequence = 0;
                input.available = sampled.second;
                if ((input.kind == SourceKind::action ||
                     input.kind == SourceKind::clocked_action) &&
                    input.action.kind == EventKind::submit && input.action.order.sent.value == 0)
                    input.action.order.sent = sampled.second;
                step.outcome = runtime_->append(input);
                step.dequeued = true;
                step.durable_input_sequence = runtime_->input_sequence();
                step.durable_account_sequence = runtime_->engine().sequence();
            }
            sampled = sample(); // no effect is exposed before a post-commit deadline check
            const auto after_loss = inbox_.take_fault();
            if (after_loss != Status::ok) {
                step.queue_fault = true;
                (void)fault(after_loss, sampled.second);
            }
            sampled = sample();
            const auto after =
                pump_.poll(sampled.first, runtime_->engine(), timer_sink, runtime_->next_wakeup());
            if (after.status != Status::ok)
                throw JournalError(JournalFailure::incompatible,
                                   "Ingress post-commit wakeup fault");
            if (after.due)
                step.wake = after;
            step.depth = inbox_.size();
            step.ingress_blocked = inbox_.loss_latched() || inbox_.stopped() ||
                                   runtime_->service().phase != ServicePhase::admitted;
            return step;
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    [[nodiscard]] Status outbound_gate(DispatchKind kind) const {
        if (poisoned_)
            return Status::unavailable;
        if (kind == DispatchKind::cancel)
            return Status::ok;
        if (inbox_.stopped())
            return Status::wrong_state;
        if (inbox_.loss_latched())
            return Status::capacity;
        return runtime_->service().phase == ServicePhase::admitted ? Status::ok
                                                                   : Status::unavailable;
    }
    // Consumer-only: caller must obtain authoritative transport evidence first.
    [[nodiscard]] SourceOutcome reconcile_handoff(std::uint64_t attempt, Handoff proof, Time raw) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        try {
            OutboxDispatcher driver(*runtime_);
            return driver.resolve(attempt, proof, administrative_time(raw));
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    [[nodiscard]] SourceOutcome close_unsent(std::uint64_t attempt, Time raw) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        try {
            OutboxDispatcher driver(*runtime_);
            return driver.close(attempt, administrative_time(raw));
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    template <class Transport>
    [[nodiscard]] DispatchOutcome dispatch(DispatchKind kind, std::uint64_t ref,
                                           Transport&& transport) {
        if (poisoned_)
            throw JournalError(JournalFailure::poisoned, "Ingress service poisoned");
        try {
            OutboxDispatcher driver(*runtime_);
            auto result = driver.send(
                kind, ref, [&] { return administrative_time(raw_now()); },
                [&](DispatchKind k) { return outbound_gate(k); }, transport);
            const auto* a = runtime_->outbox().find(result.attempt);
            if (!a)
                throw JournalError(JournalFailure::poisoned,
                                   "Outbox attempt unavailable; stop before retry");
            const auto* o = a ? runtime_->engine().order(a->command.order.id) : nullptr;
            if (kind == DispatchKind::order && a && o && o->state == OrderState::cancel_pending &&
                (a->phase == DispatchPhase::blocked || a->phase == DispatchPhase::not_sent) &&
                !runtime_->outbox().possible_handoff(o->request.id)) {
                const auto closed = driver.close(result.attempt, administrative_time(raw_now()));
                if (closed.source_status != Status::ok && closed.source_status != Status::duplicate)
                    throw JournalError(JournalFailure::poisoned, "Unsent closure failed");
            }
            return result;
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    template <class Transport> [[nodiscard]] bool dispatch_one(Transport&& transport) {
        std::uint64_t cancel{}, order{};
        const auto now = logical_time(raw_now());
        if (!now)
            throw std::overflow_error("Outbox clock overflow");
        const auto retry = [&](const DispatchAttempt* a) {
            return !a ||
                   (a->phase == DispatchPhase::not_sent && now.value.value >= a->received.value &&
                    now.value.value - a->received.value >=
                        runtime_->config().service.heartbeat.value);
        };
        runtime_->engine().for_each_pending_cancel([&](const CancelAttempt& c) {
            const auto* o = runtime_->engine().order(c.order_id);
            const auto* d = runtime_->engine().delivery(c.order_id);
            if (!c.transmitted && o && d && o->state != OrderState::filled &&
                o->state != OrderState::closed &&
                (d->transmitted || d->venue_confirmed ||
                 runtime_->outbox().possible_handoff(c.order_id)) &&
                retry(runtime_->outbox().latest(DispatchKind::cancel, c.id)) &&
                (cancel == 0 || c.id < cancel))
                cancel = c.id;
        });
        if (cancel) {
            (void)dispatch(DispatchKind::cancel, cancel, transport);
            return true;
        }
        runtime_->engine().for_each_unconfirmed_order([&](const OrderRequest& r, bool sent) {
            const auto* o = runtime_->engine().order(r.id);
            const auto* a = runtime_->outbox().latest(DispatchKind::order, r.id);
            const bool close_unsent =
                o->state == OrderState::cancel_pending &&
                !runtime_->outbox().possible_handoff(r.id) &&
                (!a || a->phase == DispatchPhase::blocked || a->phase == DispatchPhase::not_sent);
            if (!sent && (close_unsent || (o->state == OrderState::submitted && retry(a))) &&
                (order == 0 || r.id < order))
                order = r.id;
        });
        if (order) {
            const auto* a = runtime_->outbox().latest(DispatchKind::order, order);
            const auto* o = runtime_->engine().order(order);
            if (a && o->state == OrderState::cancel_pending &&
                (a->phase == DispatchPhase::blocked || a->phase == DispatchPhase::not_sent)) {
                OutboxDispatcher driver(*runtime_);
                const auto closed =
                    driver.close(a->command.attempt, administrative_time(raw_now()));
                if (closed.source_status != Status::ok && closed.source_status != Status::duplicate)
                    throw JournalError(JournalFailure::poisoned, "Unsent closure failed");
            } else
                (void)dispatch(DispatchKind::order, order, transport);
            return true;
        }
        return false;
    }
    template <class Transport> void run(Transport&& transport) {
        if (!runtime_->config().service.require_outbox)
            throw std::invalid_argument("Outbox profile required");
        try {
            while (true) {
                (void)poll_with_clock([&] { return raw_now(); });
                const bool progressed = dispatch_one(transport);
                if (stopped_committed_ && inbox_.stopped() && inbox_.size() == 0 && !progressed)
                    return;
                if (progressed)
                    continue;
                auto next = pump_.next(runtime_->engine());
                const auto extra = runtime_->next_wakeup();
                if (extra && next && extra.value.value < next.value.value)
                    next = extra;
                const auto current = logical_time(raw_now());
                if (!next || !current)
                    throw std::overflow_error("Outbox wait clock");
                inbox_.wait({next.value.value > current.value.value
                                 ? next.value.value - current.value.value
                                 : 0});
            }
        } catch (...) {
            poisoned_ = true;
            inbox_.stop();
            throw;
        }
    }
    void run() {
        while (true) {
            (void)poll_with_clock([&] { return raw_now(); });
            if (stopped_committed_ && inbox_.stopped() && inbox_.size() == 0)
                return;
            auto next = pump_.next(runtime_->engine());
            const auto extra = runtime_->next_wakeup();
            if (extra && next && extra.value.value < next.value.value)
                next = extra;
            if (!next)
                throw JournalError(JournalFailure::poisoned, "No service heartbeat");
            const auto current = logical_time(raw_now());
            if (!current)
                throw std::overflow_error("Ingress logical clock overflow");
            inbox_.wait({next.value.value > current.value.value
                             ? next.value.value - current.value.value
                             : 0});
        }
    }
    // Consumer-only: the engine is never read concurrently with its writer.
    [[nodiscard]] const DurableRecordedRuntime& runtime() const noexcept {
        return *runtime_;
    }
    [[nodiscard]] std::size_t depth() const {
        return inbox_.size();
    }
    [[nodiscard]] std::uint64_t rejections() const {
        return inbox_.rejections();
    }
};
} // namespace research
