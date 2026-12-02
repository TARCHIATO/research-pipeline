#pragma once
#include "kinetic/pipeline/KineticPipeline.h"
#include "research/legacy_m1_m2.hpp"
#include <algorithm>
#include <array>
namespace research {
inline constexpr std::uint32_t native_book_schema = 3;
// Owner-thread native writer. Nothing is visible to the bridge before end().
template <std::size_t Capacity>
class NativeSnapshot final : public core::InterpretationSnapshotWriter {
    bool begun_{}, complete_{};
    std::size_t instruments_{}, count_{};

  public:
    core::InterpretationSnapshotHeader header{};
    core::InterpretationInstrument instrument{};
    std::array<core::InterpretationOrder, Capacity> orders{};
    bool begin(const core::InterpretationSnapshotHeader& h) noexcept override {
        begun_ = true;
        complete_ = false;
        instruments_ = count_ = 0;
        header = h;
        return h.instrument_count == 1 && h.active_order_count <= Capacity;
    }
    bool write_instrument(const core::InterpretationInstrument& i) noexcept override {
        if (!begun_ || instruments_ != 0)
            return false;
        instrument = i;
        ++instruments_;
        return true;
    }
    bool write_order(const core::InterpretationOrder& o) noexcept override {
        if (!begun_ || count_ == Capacity)
            return false;
        orders[count_++] = o;
        return true;
    }
    bool end() noexcept override {
        complete_ = begun_ && instruments_ == 1 && count_ == header.active_order_count;
        begun_ = false;
        return complete_;
    }
    void abort() noexcept override {
        begun_ = complete_ = false;
    }
    [[nodiscard]] bool complete() const noexcept {
        return complete_;
    }
    [[nodiscard]] std::size_t size() const noexcept {
        return count_;
    }
};
template <std::size_t Capacity = 64> class NativeBookBridge final {
    struct Order final {
        std::uint64_t id{}, lots{};
        std::int32_t ticks{};
        kinetic::contract::Side side{};
    };
    BridgeConfig config_{};
    std::array<Order, Capacity> orders_{};
    std::uint64_t source_sequence_{}, data_sequence_{}, source_feed_{}, total_lots_{};
    Status fault_{Status::unavailable};
    bool awaiting_marker_{};
    std::uint64_t snapshot_floor_{}, feed_floor_{};
    bool metadata_known_{};
    core::InterpretationInstrument metadata_{};
    [[nodiscard]] std::size_t find(std::uint64_t id) const noexcept {
        for (std::size_t i = 0; i < Capacity; ++i)
            if (orders_[i].id == id && id != 0)
                return i;
        return Capacity;
    }
    [[nodiscard]] std::size_t free() const noexcept {
        for (std::size_t i = 0; i < Capacity; ++i)
            if (orders_[i].id == 0)
                return i;
        return Capacity;
    }
    [[nodiscard]] Result<std::int32_t> ticks(std::int64_t mantissa, unsigned scale) const noexcept {
        if (mantissa <= 0 || scale > 18 || config_.tick_size.value <= 0)
            return {};
        for (unsigned i = scale; i < 6; ++i)
            if (!checked_mul(mantissa, 10, mantissa))
                return {{}, Status::overflow};
        for (unsigned i = 6; i < scale; ++i) {
            if (mantissa % 10 != 0)
                return {};
            mantissa /= 10;
        }
        const auto tick = to_ticks_exact({mantissa}, config_.tick_size);
        if (!tick)
            return {{}, tick.status};
        std::int64_t relative{};
        if (!checked_sub(tick.value.value, config_.price_origin.value, relative))
            return {{}, Status::overflow};
        if (relative < -128 || relative > 127)
            return {{}, Status::infeasible};
        return {static_cast<std::int32_t>(relative), Status::ok};
    }
    [[nodiscard]] Result<std::uint64_t> lots(std::uint64_t quantity) const noexcept {
        if (config_.lot_size.value <= 0 || quantity == 0 ||
            quantity > static_cast<std::uint64_t>(INT64_MAX))
            return {};
        const auto q = to_lots_exact({static_cast<std::int64_t>(quantity)}, config_.lot_size);
        if (!q || q.value.value <= 0)
            return {};
        return {static_cast<std::uint64_t>(q.value.value), Status::ok};
    }
    [[nodiscard]] kinetic::contract::CanonicalRecord
    record(const Order& o, kinetic::contract::EventType kind, std::uint64_t sequence,
           std::uint64_t feed, Time now) const noexcept {
        kinetic::contract::CanonicalRecord r{};
        r.kinetic_sequence = sequence;
        r.feed_sequence = feed;
        r.instrument_id = config_.destination.instrument;
        r.order_id = o.id;
        r.size_lots = o.lots;
        r.price_ticks = o.ticks;
        r.side = o.side;
        r.event_type = kind;
        r.flags = kinetic::contract::FlagPriceRelative;
        r.receive_ts_ns = r.engine_pub_ts_ns = now.value;
        return r;
    }
    [[nodiscard]] Status fail(Status s) noexcept {
        fault_ = s;
        return s;
    }

  public:
    explicit NativeBookBridge(BridgeConfig config) noexcept : config_(config) {}
    [[nodiscard]] Status status() const noexcept {
        return fault_;
    }
    [[nodiscard]] std::uint64_t source_sequence() const noexcept {
        return source_sequence_;
    }
    [[nodiscard]] std::uint64_t data_sequence() const noexcept {
        return data_sequence_;
    }
    void observe_export_boundary(const core::InterpretationEvent& e, Time now) noexcept {
        const lob::domain::SourceIdentity source{e.feed_id, e.channel_id, e.session_id,
                                                 e.trading_day};
        if (e.schema_version == 2 && source == config_.source &&
            e.exchange_timestamp <= now.value) {
            snapshot_floor_ = std::max(snapshot_floor_, e.kinetic_sequence);
            feed_floor_ = std::max(feed_floor_, e.feed_sequence);
        }
    }
    void invalidate(Status s) noexcept {
        fault_ = s;
    }
    [[nodiscard]] Status bootstrap(kinetic::pipeline::KineticPipeline<Capacity>& m2,
                                   const NativeSnapshot<Capacity>& snapshot, Time now) noexcept {
        const auto& h = snapshot.header;
        if (!snapshot.complete() || h.schema_version != 2 ||
            h.validity != lob::domain::StateValidity::Valid || h.source != config_.source ||
            snapshot.instrument.trading_state != 'T' || config_.tick_size.value <= 0 ||
            config_.lot_size.value <= 0 || snapshot.instrument.price_scale > 18 ||
            config_.destination.session == 0 || config_.destination.generation == 0 ||
            config_.destination.instrument == 0 ||
            snapshot.instrument.instrument_id != config_.source_instrument ||
            snapshot.instrument.round_lot_size == 0 ||
            (config_.require_durable_commit &&
             (!h.has_journal_sequence || h.journal_sequence == 0)) ||
            h.last_kinetic_sequence == UINT64_MAX || h.last_feed_sequence.value() == 0 ||
            h.last_kinetic_sequence < snapshot_floor_ ||
            h.last_feed_sequence.value() < feed_floor_ ||
            (metadata_known_ &&
             (snapshot.instrument.price_scale != metadata_.price_scale ||
              snapshot.instrument.round_lot_size != metadata_.round_lot_size ||
              snapshot.instrument.venue_instrument_id != metadata_.venue_instrument_id ||
              snapshot.instrument.symbol != metadata_.symbol)))
            return fail(Status::incompatible);
        NativeBookBridge next(config_);
        std::array<kinetic::contract::CanonicalRecord, Capacity> records{};
        for (std::size_t i = 0; i < snapshot.size(); ++i) {
            const auto& o = snapshot.orders[i];
            if (o.instrument_id != config_.source_instrument ||
                o.venue_instrument_id != snapshot.instrument.venue_instrument_id ||
                o.order_id == 0 || next.find(o.order_id) != Capacity ||
                (o.side != 1 && o.side != 2))
                return fail(Status::invalid);
            const auto p = ticks(o.price_ticks, snapshot.instrument.price_scale);
            const auto q = lots(o.quantity);
            if (!p || !q)
                return fail(!p ? p.status : q.status);
            if (q.value > (UINT64_C(1) << 24) - next.total_lots_)
                return fail(Status::overflow);
            next.orders_[i] = {o.order_id, q.value, p.value,
                               o.side == 1 ? kinetic::contract::Side::Bid
                                           : kinetic::contract::Side::Ask};
            next.total_lots_ += q.value;
            records[i] = record(next.orders_[i], kinetic::contract::EventType::Add, 1,
                                h.last_feed_sequence.value(), now);
        }
        kinetic::snapshot::SnapshotData data{};
        data.session_id = config_.destination.session;
        data.origin_tick = -128;
        data.source_commit_sequence = h.journal_sequence;
        if (!m2.restoreFromSnapshot(data, {records.data(), snapshot.size()}, now.value))
            return fail(Status::invalid);
        next.source_sequence_ = h.last_kinetic_sequence;
        next.source_feed_ = h.last_feed_sequence.value();
        next.snapshot_floor_ = h.last_kinetic_sequence;
        next.feed_floor_ = h.last_feed_sequence.value();
        next.metadata_known_ = true;
        next.metadata_ = snapshot.instrument;
        next.awaiting_marker_ = true;
        next.fault_ = Status::ok;
        *this = next;
        return Status::ok;
    }
    [[nodiscard]] Status apply(kinetic::pipeline::KineticPipeline<Capacity>& m2,
                               const core::InterpretationEvent& e, Time now) noexcept {
        if (fault_ != Status::ok)
            return fault_;
        const lob::domain::SourceIdentity source{e.feed_id, e.channel_id, e.session_id,
                                                 e.trading_day};
        observe_export_boundary(e, now);
        if (e.schema_version != 2 || source != config_.source || source_sequence_ == UINT64_MAX ||
            e.kinetic_sequence != source_sequence_ + 1)
            return fail(Status::gap);
        if (e.record_type == static_cast<std::uint8_t>(core::InterpretationRecordType::Control)) {
            if (e.control_kind !=
                static_cast<std::uint8_t>(core::InterpretationControlKind::SnapshotReady))
                return fail(
                    e.control_kind == static_cast<std::uint8_t>(
                                          core::InterpretationControlKind::SessionReplacement)
                        ? Status::incompatible
                    : e.control_kind ==
                            static_cast<std::uint8_t>(core::InterpretationControlKind::GapDetected)
                        ? Status::gap
                        : Status::unavailable);
            if (!awaiting_marker_ ||
                e.control_kind !=
                    static_cast<std::uint8_t>(core::InterpretationControlKind::SnapshotReady) ||
                e.feed_sequence != source_feed_)
                return fail(Status::incompatible);
            awaiting_marker_ = false;
            source_sequence_ = e.kinetic_sequence;
            return Status::ok;
        }
        if (!awaiting_marker_ &&
            e.record_type ==
                static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent) &&
            e.event_type == static_cast<std::uint8_t>(lob::domain::EventKind::Session))
            return fail(Status::unavailable);
        if (awaiting_marker_ ||
            e.record_type !=
                static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent) ||
            e.instrument_id != config_.source_instrument ||
            e.validity != static_cast<std::uint8_t>(lob::domain::StateValidity::Valid) ||
            e.transition_status !=
                static_cast<std::uint8_t>(lob::domain::TransitionStatus::Applied) ||
            e.feed_sequence != source_feed_ + 1 || e.exchange_timestamp > now.value ||
            (config_.require_durable_commit && e.commit_succeeded == 0))
            return fail(Status::incompatible);
        using E = lob::domain::EventKind;
        using T = kinetic::contract::EventType;
        const auto kind = static_cast<E>(e.event_type);
        // Administrative state never silently reopens trading. A fresh coherent
        // T snapshot and its marker are required even for a restart message.
        if (kind == E::TradingStatus || kind == E::Session)
            return fail(Status::unavailable);
        if (kind == E::InstrumentDirectory)
            return fail(Status::incompatible);
        const bool add = kind == E::AddOrder, replace = kind == E::ReplaceOrder;
        if (!add && !replace && kind != E::CancelOrder && kind != E::DeleteOrder &&
            kind != E::ExecuteOrder)
            return fail(Status::unsupported);
        if (e.order_id == 0 || (e.side != 1 && e.side != 2))
            return fail(Status::invalid);
        const auto old = find(e.order_id);
        auto slot = add ? free() : old;
        if ((add && old != Capacity) || (!add && old == Capacity))
            return fail(Status::unknown_order);
        if (slot == Capacity)
            return fail(Status::capacity);
        const auto side = e.side == 1 ? kinetic::contract::Side::Bid : kinetic::contract::Side::Ask;
        if (!add && orders_[old].side != side)
            return fail(Status::conflict);
        const auto required =
            static_cast<std::uint32_t>(core::InterpretationEventFlag::HasInstrument) |
            static_cast<std::uint32_t>(core::InterpretationEventFlag::HasOrder) |
            static_cast<std::uint32_t>(core::InterpretationEventFlag::HasQuantity);
        if ((e.flags & required) != required)
            return fail(Status::invalid);
        if (add || replace) {
            const auto prices =
                static_cast<std::uint32_t>(core::InterpretationEventFlag::HasPrice) |
                static_cast<std::uint32_t>(core::InterpretationEventFlag::HasPriceScale);
            if ((e.flags & prices) != prices)
                return fail(Status::invalid);
        }
        const auto q = lots(e.quantity);
        if (!q)
            return fail(q.status);
        Order updated{e.order_id, q.value, 0, side};
        std::uint64_t next_total = total_lots_;
        std::array<kinetic::contract::CanonicalRecord, 2> batch{};
        std::size_t count = 1;
        if (add || replace) {
            const auto p = ticks(e.price_ticks, e.price_scale);
            if (!p)
                return fail(p.status);
            updated.ticks = p.value;
            if (replace) {
                if (e.secondary_id == 0 || e.secondary_id == e.order_id ||
                    find(e.secondary_id) != Capacity)
                    return fail(Status::conflict);
                updated.id = e.secondary_id;
                next_total -= orders_[old].lots;
                count = 2;
                batch[0] =
                    record(orders_[old], T::Delete, data_sequence_ + 1, e.feed_sequence, now);
            }
            if (q.value > (UINT64_C(1) << 24) - next_total)
                return fail(Status::overflow);
            next_total += q.value;
            batch[count - 1] =
                record(updated, T::Add, data_sequence_ + count, e.feed_sequence, now);
        } else {
            if (q.value > orders_[old].lots ||
                (kind == E::DeleteOrder && q.value != orders_[old].lots))
                return fail(Status::overfill);
            updated = orders_[old];
            updated.lots -= q.value;
            next_total -= q.value;
            auto reduction = orders_[old];
            reduction.lots = q.value;
            batch[0] = record(reduction,
                              kind == E::CancelOrder    ? T::Cancel
                              : kind == E::ExecuteOrder ? T::Execute
                                                        : T::Delete,
                              data_sequence_ + 1, e.feed_sequence, now);
        }
        if (data_sequence_ > kinetic::contract::kSequenceNone - 1 - count)
            return fail(Status::overflow);
        for (std::size_t i = 0; i < count; ++i) {
            if (m2.processEvent(config_.destination.session, batch[i], now.value).status !=
                kinetic::pipeline::ProcessStatus::Applied)
                return fail(Status::invalid); // no publication until a fresh successful snapshot
        }
        orders_[slot] = updated.lots == 0 ? Order{} : updated;
        total_lots_ = next_total;
        source_sequence_ = e.kinetic_sequence;
        source_feed_ = e.feed_sequence;
        data_sequence_ += count;
        return Status::ok;
    }
    [[nodiscard]] Result<Observation> quote(std::uint64_t sequence, Time exchange,
                                            Time now) const noexcept {
        if (fault_ != Status::ok || awaiting_marker_)
            return {{}, Status::unavailable};
        std::int32_t bid = -129, ask = 128;
        std::uint64_t buy{}, sell{};
        for (const auto& o : orders_)
            if (o.id != 0) {
                if (o.side == kinetic::contract::Side::Bid) {
                    if (o.ticks > bid) {
                        bid = o.ticks;
                        buy = o.lots;
                    } else if (o.ticks == bid)
                        buy += o.lots;
                } else {
                    if (o.ticks < ask) {
                        ask = o.ticks;
                        sell = o.lots;
                    } else if (o.ticks == ask)
                        sell += o.lots;
                }
            }
        if (bid == -129 || ask == 128)
            return {{}, Status::unavailable};
        if (bid > ask)
            return {{}, Status::invalid};
        std::int64_t bt{}, at{};
        if (!checked_add(config_.price_origin.value, bid, bt) ||
            !checked_add(config_.price_origin.value, ask, at))
            return {{}, Status::overflow};
        const auto bp = from_ticks({bt}, config_.tick_size),
                   ap = from_ticks({at}, config_.tick_size);
        const auto bq = from_lots({static_cast<std::int64_t>(buy)}, config_.lot_size),
                   aq = from_lots({static_cast<std::int64_t>(sell)}, config_.lot_size);
        if (!bp || !ap || !bq || !aq)
            return {{}, Status::overflow};
        return {{{config_.destination, sequence, exchange, now, Quality::valid, true},
                 bp.value,
                 ap.value,
                 bq.value,
                 aq.value},
                Status::ok};
    }
};
} // namespace research
