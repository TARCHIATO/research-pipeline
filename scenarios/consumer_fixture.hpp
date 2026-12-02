#pragma once
#include "producer_fixture.hpp"
#include "research/source_control.hpp"
#include "state_fixture.hpp"
#include <fstream>
namespace research::qualification {
inline risk_consumer::Frame consumer_frame(const SessionEngine& core, Time now) {
    risk_consumer::Frame f{};
    f.risk = core.risk_state();
    const auto& s = f.risk;
    auto& c = f.context;
    c.stamp = {s.identity,  s.sequence, s.sequence, s.digest, s.decision.id, s.publication_version,
               s.native.id, 0,          0,          s.asof,   s.asof};
    c.now = now;
    const auto safety = core.safety(now);
    c.permission = safety.permission;
    c.increase_until = {std::min(safety.soft_until.value, safety.dependency_until.value)};
    c.reduce_until = safety.hold_until;
    c.market_ready = true;
    return f;
}
inline void consumer_row(std::ostream& o, unsigned id, const risk_consumer::Frame& f,
                         const risk_consumer::Intent& p, bool header = false) {
    if (header) {
        o << "id,source,account,digest,now,model_status,fault,model_until,decision_until,cost_"
             "until,increase_until,reduce_until,service_until,native_until,producer_until,delta,"
             "child,requested,quantity,side,status,reason,until,position,pending_buy,pending_sell,"
             "quota,pace,may_increase,may_reduce,publication,native_required,producer_enabled\n";
        return;
    }
    const auto& s = f.risk;
    const auto& c = f.context;
    o << id << ',' << c.stamp.source_sequence << ',' << s.sequence << ',' << s.digest << ','
      << c.now.value << ',' << unsigned(s.model_status) << ',' << unsigned(s.fault) << ','
      << s.model_until.value << ',' << s.decision_until.value << ',' << s.costs.valid_until.value
      << ',' << c.increase_until.value << ',' << c.reduce_until.value << ','
      << c.service_until.value << ',' << s.native.valid_until.value << ','
      << f.diagnostics.estimate.inputs.valid_until.value << ',' << s.runtime_delta.value << ','
      << s.constraint_child.value << ',' << p.request.maximum.value << ',' << p.quantity.value
      << ',' << unsigned(p.side) << ',' << unsigned(p.status) << ',' << unsigned(p.reason) << ','
      << p.valid_until.value << ',' << s.account.position.value << ','
      << s.account.pending_buy.value << ',' << s.account.pending_sell.value << ','
      << s.quota_used.value << ',' << s.pacing.available.value << ',' << c.permission.may_increase
      << ',' << c.permission.may_reduce << ',' << s.publication_version << ',' << s.native_required
      << ',' << c.producer_enabled << '\n';
}
// Actual native pipeline warmup, with the automatic risk publisher. The native
// owner remains live for dirty/unpublished-book tests after warmup.
class ConsumerNative final {
  public:
    SourceConfig config;
    std::unique_ptr<NativeFixture> owner;
    std::unique_ptr<DurableRecordedRuntime> runtime;
    Time last{};
    explicit ConsumerNative(const std::filesystem::path& dir, bool paced = false)
        : config(producer_config(true)),
          owner(std::make_unique<NativeFixture>(native_bridge_config().source,
                                                service_local({1'000'000'000}))) {
        config.account.risk_control.history = RiskHistoryPolicy::rolling_window;
        if (paced)
            config.account.risk_control.pacing = {true, {1}};
        config.risk_producer.estimator.sigma_floor = {1'000'000};
        config.risk_producer.estimator.ttl = {20'000'000};
        std::filesystem::create_directories(dir);
        runtime =
            DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", config);
        const auto initial = owner->latest();
        auto i = service_command(*runtime, ServiceKind::boot, {initial.value - 1000});
        insist(runtime->append(i).source_status == Status::ok, "consumer boot");
        i = service_command(*runtime, ServiceKind::calibration, {initial.value - 900});
        i.service.calibration = service_calibration(1);
        insist(runtime->append(i).source_status == Status::ok, "consumer calibration");
        i = {};
        i.kind = SourceKind::snapshot;
        i.available = {initial.value + 205};
        i.observed = initial;
        insist(owner->snapshot(i.snapshot), "consumer snapshot");
        service_envelope(i);
        insist(runtime->append(i).source_status == Status::ok, "consumer snapshot append");
        i = service_command(*runtime, ServiceKind::resume, i.available);
        insist(runtime->append(i).source_status == Status::ok, "consumer resume");
        for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
            batch(n);
            if (n >= macro_scale_bridge::kWarmupTicks - 13 &&
                n <= macro_scale_bridge::kWarmupTicks - 11) {
                i = {};
                i.kind = n == macro_scale_bridge::kWarmupTicks - 13 ? SourceKind::risk_restart
                                                                    : SourceKind::risk_sample;
                i.available = last;
                i.risk_interval_begin = {last.value - 1'000'000};
                i.risk_interval_volume = {10};
                i.risk_volume_complete = true;
                service_envelope(i);
                const auto status = runtime->append(i).source_status;
                insist(status == (n < macro_scale_bridge::kWarmupTicks - 11 ? Status::unavailable
                                                                            : Status::ok),
                       "consumer automatic risk warmup");
            }
        }
    }
    void batch(std::size_t n, bool publish = true) {
        const auto t = service_local({1'000'000'000 + n * 1'000'000});
        last = {t.value + 205};
        SourceInput b{};
        b.kind = SourceKind::batch;
        b.publish = publish;
        b.available = last;
        if (!n) {
            b.count = 1;
            b.events[0] = owner->consume();
        } else {
            b.count = 2;
            const auto offset = static_cast<std::int64_t>((n / 100) % 5);
            b.events[0] = owner->replace(true, 9999 + offset, 1000, t);
            b.events[1] = owner->replace(false, 10001 + offset, 100, {t.value + 1});
        }
        service_envelope(b);
        insist(runtime->append(b).source_status == Status::ok, "consumer native batch");
    }
    ClockEnvelope clock(Time now) const {
        return {1, 77, 1, now, 0, {}};
    }
};
} // namespace research::qualification
