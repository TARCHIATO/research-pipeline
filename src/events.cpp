#include "research/events.hpp"
#include <bit>
#include <limits>
#include <type_traits>
namespace research {
namespace {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
struct Writer {
    std::span<std::byte> out;
    std::size_t at{};
    bool good{true};
    void u(std::uint64_t x, std::size_t bytes = 8) noexcept {
        if (bytes > out.size() - at) {
            good = false;
            return;
        }
        for (std::size_t i = 0; i < bytes; ++i)
            out[at++] = static_cast<std::byte>((x >> (8 * i)) & 255U);
    }
    void i(std::int64_t x) noexcept {
        u(std::bit_cast<std::uint64_t>(x));
    }
    void d(double x) noexcept {
        u(std::bit_cast<std::uint64_t>(x));
    }
    void identity(const Identity& x) noexcept {
        u(x.session);
        u(x.generation);
        u(x.instrument, 4);
    }
    void stamp(const Stamp& x) noexcept {
        identity(x.identity);
        u(x.sequence);
        u(x.exchange.value);
        u(x.available.value);
        u(static_cast<std::uint8_t>(x.quality), 1);
        u(x.full_snapshot ? 1 : 0, 1);
    }
};
struct Reader {
    std::span<const std::byte> in;
    std::size_t at{};
    bool good{true};
    std::uint64_t u(std::size_t bytes = 8) noexcept {
        if (bytes > in.size() - at) {
            good = false;
            return 0;
        }
        std::uint64_t x{};
        for (std::size_t i = 0; i < bytes; ++i)
            x |= static_cast<std::uint64_t>(std::to_integer<unsigned>(in[at++])) << (8 * i);
        return x;
    }
    std::int64_t i() noexcept {
        return std::bit_cast<std::int64_t>(u());
    }
    double d() noexcept {
        return std::bit_cast<double>(u());
    }
    Identity identity() noexcept {
        const auto s = u(), g = u();
        const auto instrument = u(4);
        return {s, g, static_cast<std::uint32_t>(instrument)};
    }
    Stamp stamp() noexcept {
        Stamp x{};
        x.identity = identity();
        x.sequence = u();
        x.exchange = {u()};
        x.available = {u()};
        const auto quality = u(1), snapshot = u(1);
        if (quality > 2 || snapshot > 1)
            good = false;
        x.quality = static_cast<Quality>(quality);
        x.full_snapshot = snapshot == 1;
        return x;
    }
};
constexpr auto crc_table = [] {
    std::array<std::uint64_t, 256> table{};
    for (std::size_t n = 0; n < table.size(); ++n) {
        std::uint64_t x = static_cast<std::uint64_t>(n) << 56;
        for (unsigned b = 0; b < 8; ++b)
            x = (x & UINT64_C(0x8000000000000000)) ? (x << 1) ^ UINT64_C(0x42f0e1eba9ea3693)
                                                   : x << 1;
        table[n] = x;
    }
    return table;
}();
bool known(EventKind kind) noexcept {
    return kind >= EventKind::observation && kind <= EventKind::risk_update;
}
} // namespace
std::uint64_t crc64(std::span<const std::byte> bytes, std::uint64_t initial) noexcept {
    auto x = initial;
    for (const auto b : bytes)
        x = crc_table[static_cast<std::size_t>((x >> 56) ^ std::to_integer<unsigned>(b))] ^
            (x << 8);
    return x;
}
Result<EncodedEvent> encode_event(const Event& e) noexcept {
    if (!known(e.kind))
        return {{}, Status::unsupported};
    if (e.kind == EventKind::observation && e.observation.stamp.quality > Quality::invalid)
        return {{}, Status::invalid};
    if (e.kind == EventKind::submit && e.order.side != Side::buy && e.order.side != Side::sell)
        return {{}, Status::invalid};
    if (e.kind == EventKind::cash_posting && e.cash.kind > CashKind::financing_adjustment)
        return {{}, Status::invalid};
    if (e.kind == EventKind::native_control && e.native.status > Status::unsupported)
        return {{}, Status::invalid};
    if (e.kind == EventKind::parent_start && e.parent.side != Side::buy &&
        e.parent.side != Side::sell)
        return {{}, Status::invalid};
    if (e.kind == EventKind::forecast &&
        (e.forecast.origin > ForecastOrigin::zero_reference ||
         e.forecast.reason > Status::unsupported || e.forecast.basis.quality > Quality::invalid))
        return {{}, Status::invalid};
    EncodedEvent out{};
    Writer w{out.bytes};
    w.u(e.kind == EventKind::risk_update   ? risk_update_event_schema
        : e.kind == EventKind::cost_update ? cost_update_event_schema
                                           : event_schema_version,
        4);
    w.u(e.sequence);
    w.u(e.available.value);
    w.u(static_cast<std::uint16_t>(e.kind), 2);
    if (e.kind == EventKind::observation) {
        w.stamp(e.observation.stamp);
        w.i(e.observation.bid.value);
        w.i(e.observation.ask.value);
        w.i(e.observation.bid_size.value);
        w.i(e.observation.ask_size.value);
    } else if (e.kind == EventKind::submit) {
        const auto& o = e.order;
        w.u(o.id);
        w.u(o.decision_id);
        w.identity(o.identity);
        w.u(static_cast<std::uint8_t>(o.side), 1);
        w.i(o.quantity.value);
        w.u(o.sent.value);
        w.u(o.parent_id);
    } else if (e.kind == EventKind::fill) {
        const auto& f = e.fill;
        w.u(f.id);
        w.u(f.order_id);
        w.identity(f.identity);
        w.i(f.quantity.value);
        w.i(f.price.value);
        w.i(f.fees.value);
        w.u(f.exchange.value);
        w.u(f.available.value);
    } else if (e.kind == EventKind::fill_correction) {
        const auto& c = e.correction;
        w.u(c.id);
        w.u(c.fill_id);
        w.u(c.expected_revision);
        w.u(c.source_id);
        w.identity(c.identity);
        w.i(c.quantity.value);
        w.i(c.price.value);
        w.i(c.fees.value);
        w.u(c.available.value);
    } else if (e.kind == EventKind::cash_posting) {
        const auto& c = e.cash;
        w.u(c.id);
        w.u(c.source_id);
        w.u(c.reference_id);
        w.identity(c.identity);
        w.u(static_cast<std::uint8_t>(c.kind), 1);
        w.i(c.amount.value);
        w.u(c.period_begin.value);
        w.u(c.period_end.value);
        w.u(c.available.value);
    } else if (e.kind == EventKind::order_closure) {
        const auto& c = e.closure;
        w.u(c.id);
        w.u(c.source_id);
        w.u(c.order_id);
        w.identity(c.identity);
        w.i(c.expected_filled.value);
        w.u(c.through_exchange.value);
        w.u(c.available.value);
    } else if (e.kind == EventKind::account_reconciliation) {
        const auto& c = e.reconciliation;
        w.u(c.id);
        w.u(c.source_id);
        w.identity(c.identity);
        w.i(c.cash.value);
        w.i(c.fees.value);
        w.i(c.financing.value);
        w.i(c.position.value);
        w.u(c.fill_count);
        w.u(c.correction_count);
        w.u(c.cash_posting_count);
        w.u(c.borrow_revision);
        w.u(c.through_exchange.value);
        w.u(c.available.value);
    } else if (e.kind == EventKind::borrow_update) {
        const auto& c = e.borrow;
        w.u(c.id);
        w.u(c.source_id);
        w.u(c.expected_revision);
        w.identity(c.identity);
        w.i(c.max_short.value);
        w.u(c.available.value);
    } else if (e.kind == EventKind::native_control) {
        const auto& c = e.native;
        w.u(c.id);
        w.u(c.source);
        w.identity(c.identity);
        w.u(c.based_on_event);
        w.u(c.market_sequence);
        w.u(c.decision_id);
        w.u(c.valid_until.value);
        w.i(c.maximum_delta.value);
        w.u(static_cast<std::uint8_t>(c.status), 1);
        w.u(c.parent_id);
    } else if (e.kind == EventKind::parent_start) {
        const auto& m = e.parent;
        w.u(m.id);
        w.u(m.source);
        w.identity(m.identity);
        w.u(static_cast<std::uint8_t>(m.side), 1);
        w.i(m.quantity.value);
        w.u(m.deadline.value);
        w.u(m.allow_short ? 1 : 0, 1);
    } else if (e.kind == EventKind::parent_cancel) {
        const auto& c = e.parent_cancel;
        w.u(c.parent_id);
        w.u(c.source);
        w.identity(c.identity);
    } else if (e.kind == EventKind::epoch_begin) {
        const auto& c = e.epoch;
        w.u(c.id);
        w.u(c.source);
        w.identity(c.account);
        w.identity(c.previous);
        w.identity(c.next);
        w.u(c.supersedes);
    } else if (e.kind == EventKind::epoch_commit) {
        const auto& c = e.epoch_commit;
        w.u(c.id);
        w.u(c.source);
        w.identity(c.account);
    } else if (e.kind == EventKind::risk_update) {
        const auto& u = e.risk_update;
        const auto& x = u.inputs;
        if (x.origin > risk_budget::Origin::causal_estimate || x.basis.quality > Quality::invalid)
            return {{}, Status::invalid};
        w.u(u.source);
        w.u(u.expected_version);
        w.u(u.version);
        w.stamp(x.basis);
        w.u(x.available.value);
        w.u(x.valid_until.value);
        w.u(x.risk_horizon.value);
        w.u(x.liquidation_horizon.value);
        w.i(x.sigma_h.value);
        w.i(x.stress_move.value);
        w.i(x.liquidation_cost.value);
        w.i(x.market_volume.value);
        w.u(x.source);
        w.u(x.version);
        w.u(static_cast<std::uint8_t>(x.origin), 1);
        for (auto b : u.provenance)
            w.u(b, 1);
    } else if (e.kind == EventKind::cost_update) {
        const auto& u = e.cost_update;
        w.u(u.source);
        w.u(u.expected_version);
        w.u(u.version);
        w.identity(u.identity);
        w.u(u.observed_through.value);
        w.u(u.available.value);
        w.u(u.valid_until.value);
        w.u(u.horizon.value);
        for (auto b : u.provenance)
            w.u(b, 1);
        const auto& m = u.model;
        w.d(m.buy_entry_extra);
        w.d(m.sell_entry_extra);
        w.d(m.buy_exit_extra);
        w.d(m.sell_exit_extra);
        w.d(m.readjustment);
        w.d(m.short_borrow_per_asset_second);
        w.i(m.fee_per_asset.value);
    } else if (e.kind == EventKind::forecast) {
        const auto& f = e.forecast;
        w.u(f.source);
        w.u(f.based_on_event);
        w.u(f.model_version);
        w.u(f.support);
        for (auto b : f.model_sha256)
            w.u(b, 1);
        w.stamp(f.basis);
        w.u(f.available.value);
        w.u(f.valid_until.value);
        w.u(f.latency.value);
        w.u(f.horizon.value);
        w.d(f.mean);
        w.d(f.residual_second_moment);
        w.d(f.q10);
        w.d(f.q50);
        w.d(f.q90);
        w.u(static_cast<std::uint8_t>(f.origin), 1);
        w.u(static_cast<std::uint8_t>(f.reason), 1);
        w.u(f.pooled ? 1 : 0, 1);
    } else if (e.kind != EventKind::timer) {
        w.u(e.reference);
        w.u(e.exchange.value);
    }
    out.size = w.at;
    return {out, w.good ? Status::ok : Status::overflow};
}
Result<Event> decode_event(std::span<const std::byte> bytes) noexcept {
    Reader r{bytes};
    Event e{};
    const auto schema = r.u(4);
    if (schema != event_schema_version && schema != cost_update_event_schema &&
        schema != risk_update_event_schema)
        return {{}, Status::incompatible};
    e.sequence = r.u();
    e.available = {r.u()};
    e.kind = static_cast<EventKind>(r.u(2));
    if (!known(e.kind))
        return {{}, Status::unsupported};
    if ((e.kind == EventKind::cost_update) != (schema == cost_update_event_schema) ||
        (e.kind == EventKind::risk_update) != (schema == risk_update_event_schema))
        return {{}, Status::incompatible};
    if (e.kind == EventKind::observation) {
        auto& o = e.observation;
        o.stamp = r.stamp();
        o.bid = {r.i()};
        o.ask = {r.i()};
        o.bid_size = {r.i()};
        o.ask_size = {r.i()};
    } else if (e.kind == EventKind::submit) {
        auto& o = e.order;
        o.id = r.u();
        o.decision_id = r.u();
        o.identity = r.identity();
        const auto side = r.u(1);
        if (side > 1)
            r.good = false;
        o.side = static_cast<Side>(side);
        o.quantity = {r.i()};
        o.sent = {r.u()};
        o.parent_id = r.u();
    } else if (e.kind == EventKind::fill) {
        auto& f = e.fill;
        f.id = r.u();
        f.order_id = r.u();
        f.identity = r.identity();
        f.quantity = {r.i()};
        f.price = {r.i()};
        f.fees = {r.i()};
        f.exchange = {r.u()};
        f.available = {r.u()};
    } else if (e.kind == EventKind::fill_correction) {
        auto& c = e.correction;
        c.id = r.u();
        c.fill_id = r.u();
        c.expected_revision = r.u();
        c.source_id = r.u();
        c.identity = r.identity();
        c.quantity = {r.i()};
        c.price = {r.i()};
        c.fees = {r.i()};
        c.available = {r.u()};
    } else if (e.kind == EventKind::cash_posting) {
        auto& c = e.cash;
        c.id = r.u();
        c.source_id = r.u();
        c.reference_id = r.u();
        c.identity = r.identity();
        const auto kind = r.u(1);
        if (kind > 3)
            r.good = false;
        c.kind = static_cast<CashKind>(kind);
        c.amount = {r.i()};
        c.period_begin = {r.u()};
        c.period_end = {r.u()};
        c.available = {r.u()};
    } else if (e.kind == EventKind::order_closure) {
        auto& c = e.closure;
        c.id = r.u();
        c.source_id = r.u();
        c.order_id = r.u();
        c.identity = r.identity();
        c.expected_filled = {r.i()};
        c.through_exchange = {r.u()};
        c.available = {r.u()};
    } else if (e.kind == EventKind::account_reconciliation) {
        auto& c = e.reconciliation;
        c.id = r.u();
        c.source_id = r.u();
        c.identity = r.identity();
        c.cash = {r.i()};
        c.fees = {r.i()};
        c.financing = {r.i()};
        c.position = {r.i()};
        c.fill_count = r.u();
        c.correction_count = r.u();
        c.cash_posting_count = r.u();
        c.borrow_revision = r.u();
        c.through_exchange = {r.u()};
        c.available = {r.u()};
    } else if (e.kind == EventKind::borrow_update) {
        auto& c = e.borrow;
        c.id = r.u();
        c.source_id = r.u();
        c.expected_revision = r.u();
        c.identity = r.identity();
        c.max_short = {r.i()};
        c.available = {r.u()};
    } else if (e.kind == EventKind::native_control) {
        auto& c = e.native;
        c.id = r.u();
        c.source = r.u();
        c.identity = r.identity();
        c.based_on_event = r.u();
        c.market_sequence = r.u();
        c.decision_id = r.u();
        c.valid_until = {r.u()};
        c.maximum_delta = {r.i()};
        const auto status = r.u(1);
        if (status > static_cast<std::uint8_t>(Status::unsupported))
            r.good = false;
        c.status = static_cast<Status>(status);
        c.parent_id = r.u();
    } else if (e.kind == EventKind::parent_start) {
        auto& m = e.parent;
        m.id = r.u();
        m.source = r.u();
        m.identity = r.identity();
        const auto side = r.u(1);
        if (side > 1)
            r.good = false;
        m.side = static_cast<Side>(side);
        m.quantity = {r.i()};
        m.deadline = {r.u()};
        const auto short_allowed = r.u(1);
        if (short_allowed > 1)
            r.good = false;
        m.allow_short = short_allowed == 1;
    } else if (e.kind == EventKind::parent_cancel) {
        auto& c = e.parent_cancel;
        c.parent_id = r.u();
        c.source = r.u();
        c.identity = r.identity();
    } else if (e.kind == EventKind::epoch_begin) {
        auto& c = e.epoch;
        c.id = r.u();
        c.source = r.u();
        c.account = r.identity();
        c.previous = r.identity();
        c.next = r.identity();
        c.supersedes = r.u();
    } else if (e.kind == EventKind::epoch_commit) {
        auto& c = e.epoch_commit;
        c.id = r.u();
        c.source = r.u();
        c.account = r.identity();
    } else if (e.kind == EventKind::risk_update) {
        auto& u = e.risk_update;
        auto& x = u.inputs;
        u.source = r.u();
        u.expected_version = r.u();
        u.version = r.u();
        x.basis = r.stamp();
        x.available = {r.u()};
        x.valid_until = {r.u()};
        x.risk_horizon = {r.u()};
        x.liquidation_horizon = {r.u()};
        x.sigma_h = {r.i()};
        x.stress_move = {r.i()};
        x.liquidation_cost = {r.i()};
        x.market_volume = {r.i()};
        x.source = r.u();
        x.version = r.u();
        const auto origin = r.u(1);
        if (origin > 1)
            r.good = false;
        x.origin = static_cast<risk_budget::Origin>(origin);
        for (auto& b : u.provenance)
            b = static_cast<std::uint8_t>(r.u(1));
    } else if (e.kind == EventKind::cost_update) {
        auto& u = e.cost_update;
        u.source = r.u();
        u.expected_version = r.u();
        u.version = r.u();
        u.identity = r.identity();
        u.observed_through = {r.u()};
        u.available = {r.u()};
        u.valid_until = {r.u()};
        u.horizon = {r.u()};
        for (auto& b : u.provenance)
            b = static_cast<std::uint8_t>(r.u(1));
        auto& m = u.model;
        m.buy_entry_extra = r.d();
        m.sell_entry_extra = r.d();
        m.buy_exit_extra = r.d();
        m.sell_exit_extra = r.d();
        m.readjustment = r.d();
        m.short_borrow_per_asset_second = r.d();
        m.fee_per_asset = {r.i()};
    } else if (e.kind == EventKind::forecast) {
        auto& f = e.forecast;
        f.source = r.u();
        f.based_on_event = r.u();
        f.model_version = r.u();
        f.support = r.u();
        for (auto& b : f.model_sha256)
            b = static_cast<std::uint8_t>(r.u(1));
        f.basis = r.stamp();
        f.available = {r.u()};
        f.valid_until = {r.u()};
        f.latency = {r.u()};
        f.horizon = {r.u()};
        f.mean = r.d();
        f.residual_second_moment = r.d();
        f.q10 = r.d();
        f.q50 = r.d();
        f.q90 = r.d();
        const auto origin = r.u(1), reason = r.u(1), pooled = r.u(1);
        if (origin > 2 || reason > static_cast<std::uint8_t>(Status::unsupported) || pooled > 1)
            r.good = false;
        f.origin = static_cast<ForecastOrigin>(origin);
        f.reason = static_cast<Status>(reason);
        f.pooled = pooled == 1;
    } else if (e.kind != EventKind::timer) {
        e.reference = r.u();
        e.exchange = {r.u()};
    }
    if (!r.good || r.at != bytes.size())
        return {{}, Status::invalid};
    return {e, Status::ok};
}
Result<EncodedConfig> encode_config(const PipelineConfig& c) noexcept {
    if (!valid_closeout(c.closeout, c.order_latency) ||
        (c.closeout.enabled && (c.tracking.mode != Mode::directional || !c.risk_control.enabled ||
                                !c.cost_runtime.enabled || !c.native_control.required)))
        return {{}, Status::invalid};
    if (c.closeout.enabled) {
        auto base = c;
        base.closeout = {};
        const auto image = encode_config(base);
        if (!image)
            return image;
        EncodedConfig out{};
        Writer w{out.bytes};
        w.u(closeout_config_schema, 4);
        w.u(image.value.size, 2);
        for (const auto b : image.value.view())
            w.u(std::to_integer<unsigned>(b), 1);
        w.u(c.closeout.begin.value);
        w.u(c.closeout.deadline.value);
        out.size = w.at;
        return {out, w.good ? Status::ok : Status::overflow};
    }
    if (c.published_forecast.native_enabled) {
        if (!c.published_forecast.enabled || !c.native_control.required ||
            c.tracking.mode != Mode::directional)
            return {{}, Status::invalid};
        auto base = c;
        base.published_forecast.native_enabled = false;
        const auto image = encode_config(base);
        if (!image)
            return image;
        EncodedConfig out{};
        Writer w{out.bytes};
        w.u(native_forecast_config_schema, 4);
        w.u(image.value.size, 2);
        for (const auto b : image.value.view())
            w.u(std::to_integer<unsigned>(b), 1);
        out.size = w.at;
        return {out, w.good ? Status::ok : Status::overflow};
    }
    EncodedConfig out{};
    Writer w{out.bytes};
    if (!valid_cost_runtime(c.cost_runtime, c.tracking.mode, c.forecast.horizon, c.fee_per_asset) ||
        !valid_risk_runtime(c))
        return {{}, Status::invalid};
    if (c.cost_updates && !c.cost_runtime.enabled)
        return {{}, Status::invalid};
    const bool variant = !default_decision_policy(c.decision_policy);
    if (!valid_decision_policy(c.decision_policy, c.quantity_step) ||
        (variant && (!c.cost_runtime.enabled || c.tracking.mode != Mode::directional)))
        return {{}, Status::invalid};
    w.u(c.risk_control.history == RiskHistoryPolicy::rolling_window ? risk_history_config_schema
        : c.risk_control.pacing.enabled                             ? risk_pacing_config_schema
        : c.risk_control.enabled                                    ? risk_control_config_schema
        : variant                                                   ? decision_variant_config_schema
        : c.cost_updates
            ? (c.tracking.mode == Mode::parent_execution ? parent_cost_updates_config_schema
                                                         : cost_updates_config_schema)
        : !c.cost_runtime.enabled                   ? legacy_config_schema
        : c.tracking.mode == Mode::parent_execution ? parent_cost_config_schema
                                                    : cost_config_schema,
        4);
    w.identity(c.identity);
    w.i(c.initial_cash.value);
    w.u(c.supervision.degrade_after.value);
    w.u(c.supervision.expire_after.value);
    w.u(c.forecast.horizon.value);
    w.u(c.forecast.ttl.value);
    w.d(c.forecast.imbalance_coefficient);
    w.d(c.forecast.variance);
    w.d(c.forecast.ambiguity);
    w.d(c.target.cost_per_asset);
    w.d(c.target.risk_aversion);
    w.i(c.target.limit.value);
    w.i(c.risk.max_position.value);
    w.i(c.risk.max_notional.value);
    w.d(c.risk.max_top_participation);
    w.i(c.tracking.max_child.value);
    w.u(static_cast<std::uint8_t>(c.tracking.mode), 1);
    w.u(c.order_latency.value);
    w.i(c.fee_per_asset.value);
    w.i(c.drawdown_limit.value);
    w.u(c.accounting.correction_source);
    w.u(c.accounting.cash_source);
    w.u(c.accounting.reconciliation_source);
    w.u(c.capital.enabled ? 1 : 0, 1);
    w.i(c.capital.max_short.value);
    w.i(c.capital.max_cash_debt.value);
    w.u(c.capital.initial_margin_ppm, 4);
    w.u(c.capital.maintenance_margin_ppm, 4);
    w.u(c.capital.price_stress_ppm, 4);
    w.u(c.capital.update_source);
    w.u(c.native_control.required ? 1 : 0, 1);
    w.u(c.native_control.source);
    w.u(c.native_control.ttl.value);
    w.u(c.native_control.minimum_interval.value);
    w.u(c.parent.source);
    w.u(c.parent.decision_ttl.value);
    w.u(c.parent.round_final_lot ? 1 : 0, 1);
    w.u(c.epoch_source);
    w.i(c.quantity_step.value);
    w.u(c.fallback.reducing_hold.value);
    const auto& p = c.published_forecast;
    w.u(p.enabled ? 1 : 0, 1);
    w.u(p.allow_zero_reference ? 1 : 0, 1);
    w.u(p.source);
    w.u(p.model_version);
    w.u(p.minimum_support);
    for (auto b : p.model_sha256)
        w.u(b, 1);
    w.u(p.model_available.value);
    w.u(p.latency.value);
    w.i(p.tick.value);
    if (c.cost_runtime.enabled) {
        const auto& k = c.cost_runtime;
        w.u(k.source);
        w.u(k.version);
        w.u(k.available.value);
        w.u(k.valid_until.value);
        w.u(k.horizon.value);
        w.d(k.model.buy_entry_extra);
        w.d(k.model.sell_entry_extra);
        w.d(k.model.buy_exit_extra);
        w.d(k.model.sell_exit_extra);
        w.d(k.model.readjustment);
        w.d(k.model.short_borrow_per_asset_second);
        w.i(k.model.fee_per_asset.value);
    }
    if (variant) {
        w.u(static_cast<std::uint8_t>(c.decision_policy.variant), 1);
        w.i(c.decision_policy.fixed_sign_size.value);
        w.u(c.decision_policy.exposure_eighths, 1);
        w.u(c.cost_updates ? 1 : 0, 1);
    }
    if (c.risk_control.enabled) {
        w.u(c.cost_updates ? 1 : 0, 1);
        w.u(c.risk_control.source);
        const auto image = risk_budget::encode(c.risk_control.budget);
        if (!image)
            return {{}, image.status};
        for (auto b : image.value)
            w.u(std::to_integer<unsigned>(b), 1);
    }
    if (c.risk_control.history == RiskHistoryPolicy::rolling_window) {
        w.u(static_cast<std::uint8_t>(c.risk_control.history), 1);
        w.u(c.risk_control.pacing.enabled ? 1 : 0, 1);
    }
    if (c.risk_control.pacing.enabled)
        w.i(c.risk_control.pacing.burst.value);
    out.size = w.at;
    return {out, w.good ? Status::ok : Status::overflow};
}
Result<PipelineConfig> decode_config(std::span<const std::byte> bytes) noexcept {
    Reader r{bytes};
    PipelineConfig c{};
    const auto schema = r.u(4);
    if (schema == closeout_config_schema) {
        const auto size = r.u(2);
        if (!r.good || bytes.size() - r.at < 16 || size < 4 || size != bytes.size() - r.at - 16)
            return {{}, Status::invalid};
        Reader nested{bytes.subspan(r.at, size)};
        if (nested.u(4) == closeout_config_schema)
            return {{}, Status::invalid};
        auto base = decode_config(bytes.subspan(r.at, size));
        if (!base || base.value.closeout.enabled)
            return {{}, Status::invalid};
        r.at += size;
        base.value.closeout = {true, {r.u()}, {r.u()}};
        if (!r.good || r.at != bytes.size())
            return {{}, Status::invalid};
        const auto canonical = encode_config(base.value);
        if (!canonical || canonical.value.size != bytes.size() ||
            !std::equal(bytes.begin(), bytes.end(), canonical.value.view().begin()))
            return {{}, Status::invalid};
        return base;
    }
    if (schema == native_forecast_config_schema) {
        const auto size = r.u(2);
        if (!r.good || size != bytes.size() - r.at || size < 4)
            return {{}, Status::invalid};
        Reader nested{bytes.subspan(r.at, size)};
        const auto nested_schema = nested.u(4);
        if (nested_schema == native_forecast_config_schema ||
            nested_schema == closeout_config_schema)
            return {{}, Status::invalid};
        auto base = decode_config(bytes.subspan(r.at, size));
        if (!base || !base.value.published_forecast.enabled ||
            !base.value.native_control.required || base.value.tracking.mode != Mode::directional)
            return {{}, Status::invalid};
        base.value.published_forecast.native_enabled = true;
        return base;
    }
    if (schema != legacy_config_schema && schema != cost_config_schema &&
        schema != parent_cost_config_schema && schema != cost_updates_config_schema &&
        schema != parent_cost_updates_config_schema && schema != decision_variant_config_schema &&
        schema != risk_control_config_schema && schema != risk_pacing_config_schema &&
        schema != risk_history_config_schema)
        return {{}, Status::incompatible};
    c.identity = r.identity();
    c.initial_cash = {r.i()};
    c.supervision.degrade_after = {r.u()};
    c.supervision.expire_after = {r.u()};
    c.forecast.horizon = {r.u()};
    c.forecast.ttl = {r.u()};
    c.forecast.imbalance_coefficient = r.d();
    c.forecast.variance = r.d();
    c.forecast.ambiguity = r.d();
    c.target.cost_per_asset = r.d();
    c.target.risk_aversion = r.d();
    c.target.limit = {r.i()};
    c.risk.max_position = {r.i()};
    c.risk.max_notional = {r.i()};
    c.risk.max_top_participation = r.d();
    c.tracking.max_child = {r.i()};
    const auto mode = r.u(1);
    if (mode > 1)
        r.good = false;
    c.tracking.mode = static_cast<Mode>(mode);
    c.order_latency = {r.u()};
    c.fee_per_asset = {r.i()};
    c.drawdown_limit = {r.i()};
    c.accounting.correction_source = r.u();
    c.accounting.cash_source = r.u();
    c.accounting.reconciliation_source = r.u();
    const auto enabled = r.u(1);
    if (enabled > 1)
        r.good = false;
    c.capital.enabled = enabled == 1;
    c.capital.max_short = {r.i()};
    c.capital.max_cash_debt = {r.i()};
    c.capital.initial_margin_ppm = static_cast<std::uint32_t>(r.u(4));
    c.capital.maintenance_margin_ppm = static_cast<std::uint32_t>(r.u(4));
    c.capital.price_stress_ppm = static_cast<std::uint32_t>(r.u(4));
    c.capital.update_source = r.u();
    const auto native = r.u(1);
    if (native > 1)
        r.good = false;
    c.native_control.required = native == 1;
    c.native_control.source = r.u();
    c.native_control.ttl = {r.u()};
    c.native_control.minimum_interval = {r.u()};
    c.parent.source = r.u();
    c.parent.decision_ttl = {r.u()};
    const auto rounding = r.u(1);
    if (rounding > 1)
        r.good = false;
    c.parent.round_final_lot = rounding == 1;
    c.epoch_source = r.u();
    c.quantity_step = {r.i()};
    c.fallback.reducing_hold = {r.u()};
    auto& p = c.published_forecast;
    const auto published = r.u(1), reference = r.u(1);
    if (published > 1 || reference > 1)
        r.good = false;
    p.enabled = published == 1;
    p.allow_zero_reference = reference == 1;
    p.source = r.u();
    p.model_version = r.u();
    p.minimum_support = r.u();
    for (auto& b : p.model_sha256)
        b = static_cast<std::uint8_t>(r.u(1));
    p.model_available = {r.u()};
    p.latency = {r.u()};
    p.tick = {r.i()};
    c.cost_updates =
        schema == cost_updates_config_schema || schema == parent_cost_updates_config_schema;
    if (schema != legacy_config_schema) {
        auto& k = c.cost_runtime;
        k.enabled = true;
        k.source = r.u();
        k.version = r.u();
        k.available = {r.u()};
        k.valid_until = {r.u()};
        k.horizon = {r.u()};
        k.model.buy_entry_extra = r.d();
        k.model.sell_entry_extra = r.d();
        k.model.buy_exit_extra = r.d();
        k.model.sell_exit_extra = r.d();
        k.model.readjustment = r.d();
        k.model.short_borrow_per_asset_second = r.d();
        k.model.fee_per_asset = {r.i()};
    }
    if (schema == decision_variant_config_schema) {
        c.decision_policy.variant = static_cast<DecisionVariant>(r.u(1));
        c.decision_policy.fixed_sign_size = {r.i()};
        c.decision_policy.exposure_eighths = static_cast<std::uint8_t>(r.u(1));
        const auto updates = r.u(1);
        if (updates > 1)
            return {{}, Status::invalid};
        c.cost_updates = updates == 1;
        if (default_decision_policy(c.decision_policy) || c.tracking.mode != Mode::directional ||
            !valid_decision_policy(c.decision_policy, c.quantity_step))
            return {{}, Status::invalid};
    }
    if (schema == risk_control_config_schema || schema == risk_pacing_config_schema ||
        schema == risk_history_config_schema) {
        const auto updates = r.u(1);
        if (updates > 1)
            r.good = false;
        c.cost_updates = updates == 1;
        c.risk_control.enabled = true;
        c.risk_control.source = r.u();
        std::array<std::byte, risk_budget::image_size> b{};
        for (auto& v : b)
            v = static_cast<std::byte>(r.u(1));
        const auto decoded = risk_budget::decode(b);
        if (!decoded)
            return {{}, decoded.status};
        c.risk_control.budget = decoded.value;
    }
    if (schema == risk_pacing_config_schema)
        c.risk_control.pacing = {true, {r.i()}};
    if (schema == risk_history_config_schema) {
        const auto policy = r.u(1), pacing = r.u(1);
        if (policy != static_cast<std::uint8_t>(RiskHistoryPolicy::rolling_window) || pacing > 1)
            return {{}, Status::invalid};
        c.risk_control.history = RiskHistoryPolicy::rolling_window;
        if (pacing)
            c.risk_control.pacing = {true, {r.i()}};
    }
    if (((schema == cost_config_schema || schema == cost_updates_config_schema) &&
         c.tracking.mode != Mode::directional) ||
        ((schema == parent_cost_config_schema || schema == parent_cost_updates_config_schema) &&
         c.tracking.mode != Mode::parent_execution))
        return {{}, Status::invalid};
    if (!valid_cost_runtime(c.cost_runtime, c.tracking.mode, c.forecast.horizon, c.fee_per_asset) ||
        !valid_risk_runtime(c))
        return {{}, Status::invalid};
    if (!r.good || r.at != bytes.size())
        return {{}, Status::invalid};
    return {c, Status::ok};
}
} // namespace research
