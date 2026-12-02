#pragma once
#include "paired_fixture.hpp"
#include "research/outbox_dispatch.hpp"
#include "service_fixture.hpp"
#include <memory>
#include <string>
#include <vector>
namespace research::qualification {
inline void g1_require(bool b, const char* why) {
    if (!b)
        throw std::runtime_error(why);
}
inline SourceConfig g1_config(bool parent, bool hold) {
    auto c = paired_config(parent);
    c.service = service_config().service;
    c.service.require_outbox = true;
    c.account.supervision = {{5'000'000}, {20'000'000}};
    c.account.fallback.reducing_hold = {hold ? 8'000'000U : 0U};
    return c;
}
// Same canonical operational path as the durable coordinator, except storage.
// Native warm-up exports may be applied directly; active actions always pass the codec.
class MemoryRecordedRuntime final {
    SourceConfig config_;
    std::unique_ptr<SessionEngine> core_;
    std::unique_ptr<RecordedRuntime> runtime_;
    std::uint64_t inputs_{};
    SourceOutcome apply(SourceInput i) {
        return runtime_->apply(
            i, [&]() -> const SessionEngine& { return *core_; },
            [&](const Event& e) { return core_->apply(e); });
    }

  public:
    explicit MemoryRecordedRuntime(SourceConfig c)
        : config_(c), core_(std::make_unique<SessionEngine>(c.account)),
          runtime_(std::make_unique<RecordedRuntime>(c)) {}
    const SourceConfig& config() const {
        return config_;
    }
    const SessionEngine& engine() const {
        return *core_;
    }
    const ServiceView& service() const {
        return runtime_->service();
    }
    const OutboxBook& outbox() const {
        return runtime_->outbox();
    }
    bool forecast_market_ready() const noexcept {
        return runtime_->forecast_market_ready();
    }
    AdmissionState admission(Time t) const {
        return runtime_->admission(*core_, t);
    }
    std::uint64_t input_sequence() const {
        return inputs_;
    }
    SourceOutcome append(SourceInput i) {
        i.sequence = ++inputs_;
        auto b = encode_source_input(i);
        g1_require(static_cast<bool>(b), "G1 input encoding");
        auto d = decode_source_input(b.value.view());
        g1_require(static_cast<bool>(d), "G1 input decoding");
        return apply(d.value);
    }
    SourceOutcome warm(SourceInput i) {
        i.sequence = ++inputs_;
        return apply(i);
    }
};
// Semantic rows use base monetary/quantity units; IDs, state and clock are unchanged.
struct G1Row final {
    std::string label;
    std::array<std::int64_t, 47> values{};
    bool operator==(const G1Row&) const = default;
};
inline constexpr std::array<const char*, 47> g1_columns{"time_ns",
                                                        "position",
                                                        "cash_micro",
                                                        "fees_micro",
                                                        "pending_buy",
                                                        "pending_sell",
                                                        "low",
                                                        "high",
                                                        "state",
                                                        "reason",
                                                        "increase",
                                                        "reduce",
                                                        "hold",
                                                        "causes",
                                                        "soft_until",
                                                        "hold_until",
                                                        "dependency_until",
                                                        "unresolved_cancels",
                                                        "parent_executed",
                                                        "parent_live",
                                                        "parent_escrow",
                                                        "native_remaining",
                                                        "quota_time",
                                                        "financing_micro",
                                                        "pending_buy_cash",
                                                        "pending_sell_cash",
                                                        "pending_buy_fees",
                                                        "pending_sell_fees",
                                                        "cash_gap",
                                                        "initial_gap",
                                                        "maintenance_gap",
                                                        "short_gap",
                                                        "minimum_equity",
                                                        "equity",
                                                        "parent_reserve_price",
                                                        "parent_unit_fee",
                                                        "order_reserve_price",
                                                        "order_unit_fee",
                                                        "outbox_attempts",
                                                        "outbox_uncertain",
                                                        "outbox_contradictions",
                                                        "outbox_closed",
                                                        "order_remaining",
                                                        "fills",
                                                        "native_counter",
                                                        "increase_until",
                                                        "reduce_until"};
template <class Runtime> class G1Scenario final {
    Runtime& r_;
    UnitTransform scale_;
    std::unique_ptr<PairedOwner> owner_;
    Time time_{};
    std::uint64_t quote_index_{};
    bool parent_{};
    std::int64_t bid_{}, ask_{};
    std::int64_t normalize(std::int64_t n, Rational s) const {
        auto v = exact_scale(n, {s.denominator, s.numerator});
        g1_require(static_cast<bool>(v), "G1 normalization");
        return v.value;
    }
    SourceOutcome input(SourceInput i, bool warm = false) {
        if constexpr (std::is_same_v<Runtime, MemoryRecordedRuntime>) {
            if (warm)
                return r_.warm(i);
        }
        return r_.append(i);
    }
    Status quote(Time at, bool buy, bool initial = false, bool warm = true,
                 bool require_accepted = true) {
        SourceInput i{};
        i.kind = SourceKind::batch;
        i.available = {at.value + 205};
        i.publish = true;
        if (initial) {
            i.count = 1;
            i.events[0] = owner_->consume();
        } else {
            const auto offset = static_cast<std::int64_t>((quote_index_ / 100) % 5);
            Event e{};
            e.kind = EventKind::observation;
            bid_ = 99'980'000 + offset * 20'000;
            ask_ = 100'020'000 + offset * 20'000;
            e.observation.bid = {bid_};
            e.observation.ask = {ask_};
            e.observation.bid_size = {buy ? 1024 : 96};
            e.observation.ask_size = {buy ? 96 : 1024};
            const auto v = rescale_event(e, scale_);
            g1_require(static_cast<bool>(v), "G1 quote scale");
            i.count = 2;
            i.events[0] =
                owner_->replace(true, v.value.observation.bid, v.value.observation.bid_size, at);
            i.events[1] = owner_->replace(false, v.value.observation.ask,
                                          v.value.observation.ask_size, {at.value + 1});
        }
        ++quote_index_;
        service_envelope(i);
        const auto result = input(i, warm);
        if (result.source_status != Status::ok && require_accepted)
            throw std::runtime_error(
                "G1 native quote index=" + std::to_string(quote_index_) +
                " status=" + std::to_string(static_cast<unsigned>(result.source_status)) +
                " time=" + std::to_string(i.available.value) +
                " core=" + std::to_string(r_.engine().now().value));
        time_ = i.available;
        return result.source_status;
    }
    void command(ServiceKind kind, Time now) {
        auto i = service_command(r_, kind, now);
        if (kind == ServiceKind::calibration)
            i.service.calibration = service_calibration(1);
        if (kind == ServiceKind::fault)
            i.service.reason = Status::gap;
        g1_require(input(i).source_status == Status::ok, "G1 service command");
        time_ = now;
    }
    void snapshot(Time now) {
        SourceInput i{};
        i.kind = SourceKind::snapshot;
        i.observed = owner_->latest();
        i.available = now;
        g1_require(owner_->snapshot(i.snapshot), "G1 owner snapshot");
        service_envelope(i);
        const auto result = input(i);
        if (result.source_status != Status::ok)
            throw std::runtime_error("G1 snapshot status=" +
                                     std::to_string(static_cast<unsigned>(result.source_status)) +
                                     " observed=" + std::to_string(i.observed.value) +
                                     " fence=" + std::to_string(r_.service().fence.value));
        time_ = now;
    }
    void event(Event e, Time now) {
        auto scaled = rescale_event(e, scale_);
        g1_require(static_cast<bool>(scaled), "G1 event scale");
        SourceInput i{};
        i.kind = SourceKind::action;
        i.action = scaled.value;
        i.available = now;
        service_envelope(i);
        const auto out = input(i);
        g1_require(out.source_status == Status::ok, "G1 business fact");
        time_ = now;
    }
    void send(DispatchKind kind, std::uint64_t ref) {
        BasicOutboxDispatcher<Runtime> d(r_);
        auto tick = time_.value;
        auto out = d.send(
            kind, ref, [&] { return Time{++tick}; }, [](DispatchKind) { return Status::ok; },
            [&](const DispatchCommand& c) {
                g1_require(c.kind == kind && c.reference == ref, "G1 transport reference");
                if (kind == DispatchKind::order)
                    g1_require(c.tif == DispatchTif::ioc, "G1 IOC");
                return TransportResult{Handoff::handed_off, {tick}};
            });
        g1_require(out.called && out.status == Status::ok, "G1 fresh transport handoff");
        time_ = {tick};
    }
    void fill(std::uint64_t fid, std::uint64_t oid, std::int64_t qty, std::int64_t price,
              Time exchange, Time available) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {fid,      oid,      r_.config().account.identity, {qty}, {price}, {qty * 1600},
                  exchange, available};
        event(e, available);
    }
    void timer(Time now) {
        SourceInput i{};
        i.kind = SourceKind::timer;
        i.available = now;
        (void)input(i);
        time_ = now;
    }

  public:
    std::vector<G1Row> rows;
    explicit G1Scenario(Runtime& r, UnitTransform s, bool parent)
        : r_(r), scale_(s),
          owner_(std::make_unique<PairedOwner>(r.config(), s, service_local({1'000'000'000}))),
          parent_(parent) {}
    void row(const char* name) {
        const auto view = r_.admission(time_);
        const auto& s = view.account;
        const auto& a = r_.engine().account();
        const auto p = r_.engine().parent();
        const auto* o = r_.engine().order(2);
        const auto box = r_.outbox().view();
        const auto& out = r_.engine().last_outcome();
        G1Row row{};
        row.label = name;
        row.values = {static_cast<std::int64_t>(time_.value),
                      a.position.value,
                      a.cash.value,
                      a.fees.value,
                      a.pending_buy.value,
                      a.pending_sell.value,
                      s.exposure.minimum.value,
                      s.exposure.maximum.value,
                      static_cast<std::int64_t>(view.intent.state),
                      static_cast<std::int64_t>(view.intent.reason),
                      view.intent.may_increase,
                      view.intent.may_reduce,
                      s.hold_reductions,
                      static_cast<std::int64_t>(s.causes),
                      static_cast<std::int64_t>(s.soft_until.value),
                      static_cast<std::int64_t>(s.hold_until.value),
                      static_cast<std::int64_t>(s.dependency_until.value),
                      static_cast<std::int64_t>(r_.engine().last_outcome().unresolved_cancels),
                      p.executed.value,
                      p.live.value,
                      p.escrow.value,
                      r_.engine().last_outcome().native_remaining.value,
                      static_cast<std::int64_t>(r_.engine().native_grant_time().value),
                      a.financing.value,
                      a.pending_buy_cash.value,
                      a.pending_sell_cash.value,
                      a.pending_buy_fees.value,
                      a.pending_sell_fees.value,
                      out.capital.cash_gap.value,
                      out.capital.initial_gap.value,
                      out.capital.maintenance_gap.value,
                      out.capital.short_gap.value,
                      out.capital.minimum_equity.value,
                      out.equity.value,
                      p.escrow_price.value,
                      p.escrow_unit_fee.value,
                      o ? o->reserve_price.value : 0,
                      o ? o->reserve_fee.value : 0,
                      static_cast<std::int64_t>(box.attempts),
                      static_cast<std::int64_t>(box.uncertain),
                      static_cast<std::int64_t>(box.contradictions),
                      static_cast<std::int64_t>(box.closed),
                      o ? o->request.quantity.value - o->filled.value : 0,
                      static_cast<std::int64_t>(a.fill_count),
                      static_cast<std::int64_t>(r_.engine().native_counter()),
                      static_cast<std::int64_t>(view.increase_until.value),
                      static_cast<std::int64_t>(view.reduce_until.value)};
        for (const auto j : {1U, 4U, 5U, 6U, 7U, 18U, 19U, 20U, 21U, 31U, 42U})
            row.values[j] = normalize(row.values[j], scale_.quantity);
        for (const auto j : {2U, 3U, 23U, 24U, 25U, 26U, 27U, 28U, 29U, 30U, 32U, 33U})
            row.values[j] = normalize(row.values[j], scale_.money);
        const Rational price{scale_.money.numerator * scale_.quantity.denominator,
                             scale_.money.denominator * scale_.quantity.numerator};
        for (const auto j : {34U, 35U, 36U, 37U})
            row.values[j] = normalize(row.values[j], price);
        rows.push_back(row);
    }
    void run(bool full_recovery = false, bool hard_interrupt = false, bool deferred = false) {
        const auto initial = owner_->latest();
        command(ServiceKind::boot, {initial.value - 1000});
        command(ServiceKind::calibration, {initial.value - 900});
        snapshot({initial.value + 205});
        command(ServiceKind::resume, time_);
        for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
            const auto t = service_local({1'000'000'000 + n * 1'000'000});
            if (parent_ && n + 1 == macro_scale_bridge::kWarmupTicks) {
                Event e{};
                e.kind = EventKind::parent_start;
                e.parent = {42,        8,    r_.config().account.identity,
                            Side::buy, {12}, {t.value + 100'000'000'000},
                            false};
                event(e, {t.value + 204});
            }
            quote(t, true, n == 0);
        }
        row("ready_buy");
        g1_require(normalize(r_.engine().last_outcome().native_remaining.value, scale_.quantity) ==
                       12,
                   "G1 buy quota");
        Event e{};
        e.kind = EventKind::submit;
        e.order = {1,
                   r_.engine().last_outcome().decision.id,
                   r_.config().account.identity,
                   Side::buy,
                   {12},
                   {time_.value + 1},
                   parent_ ? 42U : 0U};
        event(e, e.order.sent);
        send(DispatchKind::order, 1);
        fill(1, 1, 12, ask_, time_, {time_.value + 1});
        row("bought");
        if (parent_) {
            e = {};
            e.kind = EventKind::parent_start;
            e.parent = {43,         8,    r_.config().account.identity,
                        Side::sell, {12}, {time_.value + 100'000'000'000},
                        false};
            event(e, {time_.value + 1});
        }
        bool ready = false;
        for (std::uint64_t n = 1; n <= 1100; ++n) {
            quote({initial.value + (macro_scale_bridge::kWarmupTicks - 1 + n) * 1'000'000}, false);
            if (normalize(r_.engine().last_outcome().native_remaining.value, scale_.quantity) ==
                -12) {
                ready = true;
                break;
            }
        }
        g1_require(ready, "G1 sell quota after cadence");
        row("ready_reduce");
        e = {};
        e.kind = EventKind::submit;
        e.order = {2,
                   r_.engine().last_outcome().decision.id,
                   r_.config().account.identity,
                   Side::sell,
                   {12},
                   {time_.value + 1},
                   parent_ ? 43U : 0U};
        event(e, e.order.sent);
        if (!deferred)
            send(DispatchKind::order, 2);
        row("reserved_reduce");
        const auto quote_time = r_.engine().last_outcome().decision.created;
        const Time soft{quote_time.value + 5'000'001};
        timer(soft);
        row("degraded");
        const bool held = r_.config().account.fallback.reducing_hold.value != 0;
        g1_require((r_.engine().cancel(1) == nullptr) == held, "G1 policy cancellation");
        if (deferred) {
            if (held)
                send(DispatchKind::order, 2);
            else {
                BasicOutboxDispatcher<Runtime> d(r_);
                auto tick = time_.value;
                unsigned calls{};
                const auto outcome = d.send(
                    DispatchKind::order, 2, [&] { return Time{++tick}; },
                    [](DispatchKind) { return Status::ok; },
                    [&](const DispatchCommand&) {
                        ++calls;
                        return TransportResult{};
                    });
                g1_require(!outcome.called && calls == 0,
                           "G1 cancelled unsent order must not reach transport");
                g1_require(d.close(outcome.attempt, {++tick}).source_status == Status::ok,
                           "G1 close proven unsent reservation");
                time_ = {tick};
                row("unsent_closed");
                return;
            }
        }
        fill(2, 2, 4, bid_, {time_.value - 1}, {time_.value + 1});
        row("late_partial");
        if (hard_interrupt) {
            command(ServiceKind::fault, {soft.value + 2});
            row("gap_preempts_hold");
            g1_require(r_.engine().cancel(1) != nullptr,
                       "G1 hard fault cancels reduction immediately");
        }
        timer({quote_time.value + 13'000'001});
        row("hold_expired");
        g1_require(r_.engine().cancel(1) != nullptr, "G1 bounded cancellation");
        send(DispatchKind::cancel, 1);
        fill(3, 2, 4, bid_, {time_.value - 1}, {time_.value + 1});
        e = {};
        e.kind = EventKind::cancel_accepted;
        e.reference = 1;
        e.exchange = time_;
        event(e, {time_.value + 1});
        row("cancelled");
        command(ServiceKind::fault, {time_.value + 1});
        row("fault");
        auto raw = Time{time_.value + 1000};
        g1_require(quote(raw, false, false, false, false) == Status::unavailable,
                   "G1 incremental update must be refused after a gap");
        g1_require(!r_.admission(time_).intent.may_increase, "G1 incremental update cannot resume");
        auto resume = service_command(r_, ServiceKind::resume, {time_.value + 1});
        g1_require(input(resume).source_status == Status::unavailable, "G1 snapshot is mandatory");
        time_ = resume.available;
        row("resume_without_snapshot_blocked");
        // A rejected incremental update advances the fault fence. The new owner
        // snapshot must contain an observation after that fence, not just arrive later.
        const Time fresh{time_.value + 1000};
        Event refreshed{};
        refreshed.kind = EventKind::observation;
        refreshed.observation.bid = {bid_};
        refreshed.observation.ask = {ask_};
        refreshed.observation.bid_size = {96};
        refreshed.observation.ask_size = {1024};
        const auto rebuilt = rescale_event(refreshed, scale_);
        g1_require(static_cast<bool>(rebuilt), "G1 rebuilt snapshot scale");
        (void)owner_->replace(true, rebuilt.value.observation.bid,
                              rebuilt.value.observation.bid_size, fresh);
        (void)owner_->replace(false, rebuilt.value.observation.ask,
                              rebuilt.value.observation.ask_size, {fresh.value + 1});
        snapshot({owner_->latest().value + 206});
        command(ServiceKind::resume, {time_.value + 1});
        row("readmitted_without_ready");
        g1_require(!r_.admission(time_).intent.may_increase &&
                       !r_.admission(time_).intent.may_reduce,
                   "G1 service resume is not analytical readiness");
        const Time restart{owner_->latest().value + 1000};
        const auto count = full_recovery ? macro_scale_bridge::kWarmupTicks : std::size_t{1};
        for (std::size_t n = 0; n < count; ++n) {
            quote({restart.value + n * 1'000'000}, false, n == 0);
            if (n + 1 < macro_scale_bridge::kWarmupTicks)
                g1_require(!r_.admission(time_).intent.may_increase,
                           "G1 warm-up blocks early action");
        }
        row(full_recovery ? "ready_after_recovery" : "warmup_blocks_action");
        if (full_recovery)
            g1_require(r_.admission(time_).intent.may_increase,
                       "G1 complete dependencies restore admission");
        g1_require(normalize(r_.engine().account().position.value, scale_.quantity) == 4,
                   "G1 financial facts conserved across snapshot");
    }
};
} // namespace research::qualification
