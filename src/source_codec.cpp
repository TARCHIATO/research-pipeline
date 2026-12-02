#include "research/source_journal.hpp"
#include <bit>
#include <type_traits>
namespace research {
namespace {
struct Wire {
    std::span<std::byte> out{};
    std::span<const std::byte> in{};
    std::size_t at{};
    bool good{true}, reading{};
    template <class T> void x(T& value) noexcept {
        if constexpr (std::is_enum_v<T>) {
            auto v = static_cast<std::underlying_type_t<T>>(value);
            x(v);
            value = static_cast<T>(v);
        } else if constexpr (std::is_same_v<T, bool>) {
            std::uint8_t v = value ? 1 : 0;
            x(v);
            if (v > 1)
                good = false;
            value = v == 1;
        } else if constexpr (std::is_floating_point_v<T>) {
            auto v = std::bit_cast<std::uint64_t>(value);
            x(v);
            value = std::bit_cast<T>(v);
        } else {
            using U = std::make_unsigned_t<T>;
            auto v = std::bit_cast<U>(value);
            if (reading)
                v = 0;
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                if (reading) {
                    if (at < in.size())
                        v |= static_cast<U>(static_cast<U>(std::to_integer<unsigned>(in[at]))
                                            << (8 * i));
                    else
                        good = false;
                } else if (at < out.size())
                    out[at] = static_cast<std::byte>((v >> (8 * i)) & 255U);
                else
                    good = false;
                ++at;
            }
            if (reading)
                value = std::bit_cast<T>(v);
        }
    }
    template <class T> void strong(T& v) noexcept {
        auto raw = v.value();
        x(raw);
        if (reading)
            v = T{raw};
    }
    template <class T, std::size_t N> void array(std::array<T, N>& a) noexcept {
        for (auto& v : a)
            x(v);
    }
    void identity(Identity& i) noexcept {
        x(i.session);
        x(i.generation);
        x(i.instrument);
    }
    void source(lob::domain::SourceIdentity& s) noexcept {
        strong(s.feed_id);
        strong(s.channel_id);
        auto bytes = s.session_id.bytes();
        array(bytes);
        if (reading)
            s.session_id = lob::domain::SessionId{bytes};
        strong(s.trading_day);
    }
    void blob(std::span<const std::byte> b) noexcept {
        for (auto v : b)
            x(v);
    }
};
void native_config(Wire& w, NativeComposerConfig& c) noexcept {
    auto& b = c.bridge;
    w.source(b.source);
    w.identity(b.destination);
    w.x(b.source_instrument);
    w.x(b.tick_size.value);
    w.x(b.lot_size.value);
    w.x(b.require_durable_commit);
    w.x(b.price_origin.value);
    auto& u = c.units;
    w.x(u.schema);
    w.x(u.experiment);
    w.identity(u.identity);
    w.x(u.tick.value);
    w.x(u.lot.value);
    w.x(u.window_ticks);
    w.x(u.year.value);
    w.x(u.maximum_sigma.value);
    w.x(u.maximum_age.value);
    w.x(u.shared_monotonic_ns);
    w.x(u.stress_convention);
    auto& m = c.macro;
    w.x(m.c0);
    w.x(m.tau_min_ms);
    w.x(m.tau_max_ms);
    w.x(m.tau_denominator_epsilon);
    w.x(m.micro_variance_floor);
    w.x(m.noise_base);
    w.x(m.directional_threshold);
    w.x(m.volatility_threshold);
    w.x(m.trading_seconds_per_year);
    w.x(m.reset_gap_ns);
    w.x(m.volatility_cooldown_ticks);
    auto& h = c.hjb;
    w.x(h.eta_0);
    w.x(h.alpha);
    w.x(h.risk_aversion);
    w.x(h.time_horizon_seconds);
    w.x(h.terminal_penalty);
    w.x(h.rho_min);
    w.x(h.eta_min);
    w.x(h.eta_max);
    w.x(h.max_state_age_ns);
    w.x(h.timestamp_policy);
    w.x(c.window.minimum_span.value);
    w.x(c.window.minimum_returns);
    w.x(c.window.maximum_relative_disagreement);
    w.x(c.action_step.value);
    w.x(c.control_source);
}
void calibration(Wire& w, ClockCalibration& c) noexcept {
    w.x(c.source_domain);
    w.x(c.local_domain);
    w.x(c.revision);
    w.x(c.offset_ns);
    w.x(c.uncertainty.value);
    w.x(c.valid_from.value);
    w.x(c.valid_until.value);
    w.x(c.synchronized);
}
void policy(Wire& w, ServicePolicy& p) noexcept {
    w.x(p.required);
    w.x(p.authority);
    w.x(p.clocks.maximum_availability_age.value);
    w.x(p.clocks.maximum_source_delay.value);
    w.x(p.clocks.maximum_uncertainty.value);
    w.x(p.clocks.require_source_delay);
    w.x(p.heartbeat.value);
    w.x(p.require_outbox);
}
void service(Wire& w, ServiceCommand& s) noexcept {
    w.x(s.kind);
    w.x(s.id);
    w.x(s.authority);
    w.x(s.boot);
    w.x(s.expected_boot);
    calibration(w, s.calibration);
    w.x(s.reason);
    if (s.kind < ServiceKind::boot || s.kind > ServiceKind::resume ||
        s.reason > Status::unsupported)
        w.good = false;
}
void clocked(Wire& w, ClockEnvelope& e) noexcept {
    w.x(e.boot);
    w.x(e.source_domain);
    w.x(e.revision);
    w.x(e.received.value);
    w.x(e.count);
    if (e.count > 64) {
        w.good = false;
        return;
    }
    for (std::size_t j = 0; j < e.count; ++j)
        w.x(e.raw_source[j].value);
}
void dispatch(Wire& w, DispatchRecord& d) noexcept {
    w.x(d.stage);
    w.x(d.id);
    w.x(d.authority);
    w.x(d.boot);
    w.x(d.kind);
    w.x(d.reference);
    w.x(d.payload_hash);
    w.x(d.account_sequence);
    w.x(d.account_digest);
    w.x(d.checked.value);
    w.x(d.handoff.value);
    w.x(d.outcome);
    w.x(d.gate);
    if (d.stage < DispatchStage::prepare || d.stage > DispatchStage::close ||
        d.kind < DispatchKind::order || d.kind > DispatchKind::cancel ||
        d.outcome > Handoff::uncertain || d.gate > Status::unsupported)
        w.good = false;
}
void snapshot(Wire& w, NativeSnapshot<64>& s) noexcept {
    auto h = s.header;
    w.x(h.schema_version);
    w.source(h.source);
    w.strong(h.last_feed_sequence);
    w.x(h.last_kinetic_sequence);
    w.x(h.journal_sequence);
    w.x(h.has_journal_sequence);
    w.x(h.validity);
    w.array(h.state_digest.bytes);
    w.x(h.instrument_count);
    w.x(h.active_order_count);
    auto m = s.instrument;
    w.x(m.instrument_id);
    w.x(m.venue_instrument_id);
    w.x(m.price_scale);
    w.x(m.round_lot_size);
    w.array(m.symbol);
    w.x(m.trading_state);
    w.x(m.last_trade_price_ticks);
    w.x(m.cumulative_volume);
    if (h.active_order_count > 64 || h.instrument_count != 1) {
        w.good = false;
        return;
    }
    if (w.reading && (!s.begin(h) || !s.write_instrument(m))) {
        w.good = false;
        return;
    }
    for (std::size_t j = 0; j < h.active_order_count; ++j) {
        auto o = w.reading ? core::InterpretationOrder{} : s.orders[j];
        w.x(o.instrument_id);
        w.x(o.venue_instrument_id);
        w.x(o.order_id);
        w.x(o.price_ticks);
        w.x(o.quantity);
        w.x(o.time_priority);
        w.x(o.side);
        w.array(o.participant);
        if (w.reading && !s.write_order(o))
            w.good = false;
    }
    if (w.reading && !s.end())
        w.good = false;
}
void exported(Wire& w, core::InterpretationEvent& e) noexcept {
    w.x(e.schema_version);
    w.x(e.kinetic_sequence);
    w.x(e.journal_sequence);
    w.x(e.producer_timestamp_ns);
    w.x(e.record_type);
    w.x(e.transition_status);
    w.x(e.error_code);
    w.x(e.validity_before);
    w.x(e.validity_after);
    w.x(e.commit_succeeded);
    w.x(e.control_kind);
    w.x(e.reserved);
    lob::domain::SourceIdentity s{e.feed_id, e.channel_id, e.session_id, e.trading_day};
    w.source(s);
    if (w.reading) {
        e.feed_id = s.feed_id;
        e.channel_id = s.channel_id;
        e.session_id = s.session_id;
        e.trading_day = s.trading_day;
    }
    w.x(e.feed_sequence);
    w.x(e.exchange_timestamp);
    w.x(e.capture_timestamp);
    w.x(e.receive_timestamp);
    w.x(e.instrument_id);
    w.x(e.venue_instrument_id);
    w.x(e.order_id);
    w.x(e.secondary_id);
    w.x(e.price_ticks);
    w.x(e.price_scale);
    w.x(e.quantity);
    w.x(e.quantity_delta);
    w.x(e.event_type);
    w.x(e.side);
    w.x(e.validity);
    // The replay boundary is the exported scalar contract consumed by the
    // bridge. A C++ variant/object representation is never persisted.
    if (!w.reading)
        e.flags &= ~static_cast<std::uint32_t>(core::InterpretationEventFlag::HasNormalizedEvent);
    w.x(e.flags);
}
} // namespace
Result<SourceBytes> encode_source_config(const SourceConfig& input) noexcept {
    if (const auto s = native_forecast::validate(input.forecast, input.account); s != Status::ok)
        return {{}, s};
    if (input.forecast.enabled &&
        (input.account.identity != input.native.bridge.destination ||
         input.account.published_forecast.tick != input.native.bridge.tick_size))
        return {{}, Status::incompatible};
    SourceBytes bytes{};
    auto c = input;
    Wire w{bytes.bytes};
    auto schema = c.forecast.enabled ? 9U : c.risk_producer.enabled ? 8U : source_schema;
    if (risk_producer::validate(c.risk_producer, c.account) != Status::ok)
        return {{}, Status::incompatible};
    w.x(schema);
    auto account = encode_config(c.account);
    if (!account)
        return {{}, account.status};
    auto size = static_cast<std::uint16_t>(account.value.size);
    w.x(size);
    w.blob(account.value.view());
    native_config(w, c.native);
    policy(w, c.service);
    if (c.forecast.enabled)
        w.x(c.risk_producer.enabled);
    if (c.risk_producer.enabled) {
        const auto estimator = risk_estimator::encode(c.risk_producer.estimator);
        if (!estimator)
            return {{}, estimator.status};
        w.blob(estimator.value);
        w.array(c.risk_producer.provenance);
    }
    if (c.forecast.enabled) {
        w.x(c.forecast.model_size);
        for (std::size_t j = 0; j < c.forecast.model_size; ++j)
            w.x(c.forecast.model[j]);
    }
    bytes.size = w.at;
    return {bytes, w.good ? Status::ok : Status::overflow};
}
Result<SourceConfig> decode_source_config(std::span<const std::byte> bytes) noexcept {
    SourceConfig c{};
    Wire w{{}, bytes, 0, true, true};
    std::uint32_t schema{};
    w.x(schema);
    std::uint16_t size{};
    w.x(size);
    if ((schema != source_schema && schema != 8 && schema != 9) ||
        size > bytes.size() - std::min(w.at, bytes.size()))
        return {{}, Status::invalid};
    auto a = decode_config(bytes.subspan(w.at, size));
    if (!a)
        return {{}, a.status};
    w.at += size;
    if (a.value.published_forecast.enabled && schema != 9)
        return {{}, Status::unsupported};
    c.account = a.value;
    native_config(w, c.native);
    policy(w, c.service);
    if (schema == 9)
        w.x(c.risk_producer.enabled);
    if (schema == 8 || c.risk_producer.enabled) {
        if (risk_estimator::image_size > bytes.size() - std::min(w.at, bytes.size()))
            return {{}, Status::invalid};
        const auto estimator =
            risk_estimator::decode(bytes.subspan(w.at, risk_estimator::image_size));
        if (!estimator)
            return {{}, estimator.status};
        w.at += risk_estimator::image_size;
        c.risk_producer.enabled = true;
        c.risk_producer.estimator = estimator.value;
        w.array(c.risk_producer.provenance);
    }
    if (schema == 9) {
        c.forecast.enabled = true;
        w.x(c.forecast.model_size);
        if (c.forecast.model_size > c.forecast.model.size())
            return {{}, Status::invalid};
        for (std::size_t j = 0; j < c.forecast.model_size; ++j)
            w.x(c.forecast.model[j]);
    }
    if (c.forecast.enabled &&
        (c.account.identity != c.native.bridge.destination ||
         c.account.published_forecast.tick != c.native.bridge.tick_size))
        return {{}, Status::incompatible};
    if (const auto s = native_forecast::validate(c.forecast, c.account); s != Status::ok)
        return {{}, s};
    if (risk_producer::validate(c.risk_producer, c.account) != Status::ok)
        return {{}, Status::incompatible};
    return {c, w.good && w.at == bytes.size() ? Status::ok : Status::invalid};
}
Result<SourceBytes> encode_source_input(const SourceInput& original) noexcept {
    SourceBytes bytes{};
    auto i = original;
    Wire w{bytes.bytes};
    const bool risk_input = i.kind == SourceKind::risk_restart || i.kind == SourceKind::risk_sample;
    auto schema = risk_input ? 8U : source_schema;
    w.x(schema);
    w.x(i.sequence);
    w.x(i.available.value);
    w.x(i.kind);
    if (i.kind == SourceKind::snapshot || i.kind == SourceKind::clocked_snapshot) {
        if (!i.snapshot.complete())
            return {{}, Status::invalid};
        w.x(i.observed.value);
        snapshot(w, i.snapshot);
    } else if (i.kind == SourceKind::transition) {
        Event e{};
        e.kind = EventKind::epoch_begin;
        e.epoch = i.epoch;
        e.available = i.available;
        const auto encoded = encode_event(e);
        if (!encoded)
            return {{}, encoded.status};
        auto n = static_cast<std::uint16_t>(encoded.value.size);
        w.x(n);
        w.blob(encoded.value.view());
        native_config(w, i.next_native);
    } else if (i.kind == SourceKind::batch || i.kind == SourceKind::clocked_batch) {
        if (i.count == 0 || i.count > 64)
            return {{}, Status::invalid};
        w.x(i.count);
        w.x(i.publish);
        for (std::size_t n = 0; n < i.count; ++n)
            exported(w, i.events[n]);
    } else if (i.kind == SourceKind::action || i.kind == SourceKind::clocked_action) {
        if (i.action.kind == EventKind::observation || i.action.kind == EventKind::native_control ||
            i.action.kind == EventKind::forecast || i.action.kind == EventKind::epoch_begin)
            return {{}, Status::incompatible};
        i.action.sequence = 0;
        i.action.available = i.available;
        const auto a = encode_event(i.action);
        if (!a)
            return {{}, a.status};
        auto n = static_cast<std::uint16_t>(a.value.size);
        w.x(n);
        w.blob(a.value.view());
    } else if (i.kind == SourceKind::risk_restart || i.kind == SourceKind::risk_sample) {
        if (i.kind == SourceKind::risk_sample) {
            w.x(i.risk_interval_begin.value);
            w.x(i.risk_interval_volume.value);
            w.x(i.risk_volume_complete);
        }
        clocked(w, i.clock);
    } else if (i.kind == SourceKind::dispatch)
        dispatch(w, i.dispatch);
    else if (i.kind == SourceKind::service)
        service(w, i.service);
    else if (i.kind != SourceKind::timer)
        return {{}, Status::invalid};
    if (i.kind == SourceKind::clocked_snapshot || i.kind == SourceKind::clocked_batch ||
        i.kind == SourceKind::clocked_action)
        clocked(w, i.clock);
    bytes.size = w.at;
    return {bytes, w.good ? Status::ok : Status::overflow};
}
Result<SourceInput> decode_source_input(std::span<const std::byte> bytes) noexcept {
    SourceInput i{};
    Wire w{{}, bytes, 0, true, true};
    std::uint32_t schema{};
    w.x(schema);
    w.x(i.sequence);
    w.x(i.available.value);
    w.x(i.kind);
    const bool risk_input = i.kind == SourceKind::risk_restart || i.kind == SourceKind::risk_sample;
    if (schema != (risk_input ? 8U : source_schema))
        return {{}, Status::incompatible};
    if (i.kind == SourceKind::snapshot || i.kind == SourceKind::clocked_snapshot) {
        w.x(i.observed.value);
        snapshot(w, i.snapshot);
    } else if (i.kind == SourceKind::transition) {
        std::uint16_t n{};
        w.x(n);
        if (n > bytes.size() - std::min(w.at, bytes.size()))
            return {{}, Status::invalid};
        const auto e = decode_event(bytes.subspan(w.at, n));
        if (!e || e.value.kind != EventKind::epoch_begin || e.value.sequence != 0 ||
            e.value.available != i.available)
            return {{}, Status::invalid};
        i.epoch = e.value.epoch;
        w.at += n;
        native_config(w, i.next_native);
    } else if (i.kind == SourceKind::batch || i.kind == SourceKind::clocked_batch) {
        w.x(i.count);
        w.x(i.publish);
        if (i.count == 0 || i.count > 64)
            return {{}, Status::invalid};
        for (std::size_t n = 0; n < i.count; ++n)
            exported(w, i.events[n]);
    } else if (i.kind == SourceKind::action || i.kind == SourceKind::clocked_action) {
        std::uint16_t n{};
        w.x(n);
        if (n > bytes.size() - std::min(w.at, bytes.size()))
            return {{}, Status::invalid};
        const auto a = decode_event(bytes.subspan(w.at, n));
        if (!a || a.value.kind == EventKind::observation ||
            a.value.kind == EventKind::native_control || a.value.kind == EventKind::forecast ||
            a.value.kind == EventKind::epoch_begin || a.value.sequence != 0 ||
            a.value.available != i.available)
            return {{}, Status::invalid};
        i.action = a.value;
        w.at += n;
    } else if (i.kind == SourceKind::risk_restart || i.kind == SourceKind::risk_sample) {
        if (i.kind == SourceKind::risk_sample) {
            w.x(i.risk_interval_begin.value);
            w.x(i.risk_interval_volume.value);
            w.x(i.risk_volume_complete);
        }
        clocked(w, i.clock);
    } else if (i.kind == SourceKind::dispatch)
        dispatch(w, i.dispatch);
    else if (i.kind == SourceKind::service)
        service(w, i.service);
    else if (i.kind != SourceKind::timer)
        return {{}, Status::invalid};
    if (i.kind == SourceKind::clocked_snapshot || i.kind == SourceKind::clocked_batch ||
        i.kind == SourceKind::clocked_action)
        clocked(w, i.clock);
    return {i, w.good && w.at == bytes.size() ? Status::ok : Status::invalid};
}
} // namespace research
