#include "research/native_risk.hpp"
#include <limits>
namespace research::native_risk {
Collector::Collector(const SourceConfig& c, Time first_available)
    : bridge_(c.native.bridge), cadence_(c.risk_producer.estimator.cadence),
      first_(first_available) {
    if (!c.risk_producer.enabled ||
        risk_producer::validate(c.risk_producer, c.account) != Status::ok ||
        c.risk_producer.estimator.volume_mode != risk_estimator::VolumeMode::observed_trades ||
        c.native.bridge.destination != c.account.identity || c.native.bridge.lot_size.value != 1 ||
        !c.service.required || cadence_.value != native_scenario::cadence ||
        first_.value < cadence_.value)
        throw std::invalid_argument("native observed risk collector config");
}
Plan Collector::prepare(const SourceInput& m, const Observation& o, std::uint64_t event,
                        bool complete) noexcept {
    Plan p{};
    p.emit = true;
    p.input.kind = SourceKind::risk_sample;
    p.input.available = m.available;
    p.input.clock = m.clock;
    p.input.clock.count = 0;
    p.input.clock.raw_source = {};
    p.input.risk_interval_begin = view_.end;
    // Failure payload deliberately has volume_complete=false. Applying it to
    // the real producer withdraws its model, rather than retaining old credit.
    const auto fail = [&](Status s) {
        view_.fault = s;
        p.status = s;
        return p;
    };
    if (view_.fault != Status::ok)
        return fail(view_.fault);
    if (m.count > m.events.size())
        return fail(Status::invalid);
    const auto bytes = encode_source_input(m);
    if (!bytes)
        return fail(bytes.status);
    provenance::Sha256 hash;
    if (hash.update({reinterpret_cast<const std::uint8_t*>(bytes.value.bytes.data()),
                     bytes.value.size}) != Status::ok)
        return fail(Status::overflow);
    const auto digest = hash.finish();
    if (view_.quotes && o == previous_ && event == accepted_event_) {
        if (digest == last_hash_ && complete == last_complete_ && m.sequence == source_sequence_) {
            p.status = Status::duplicate;
            p.emit = false;
            return p;
        }
        return fail(Status::conflict);
    }
    if (m.kind != SourceKind::clocked_batch || !m.publish || !m.count ||
        m.count > m.events.size() || !m.sequence || !event ||
        o.stamp.identity != bridge_.destination || o.stamp.quality != Quality::valid ||
        !o.stamp.full_snapshot || !o.stamp.sequence || o.stamp.available != m.available ||
        o.bid.value <= 0 || o.ask.value <= o.bid.value || o.bid_size.value <= 0 ||
        o.ask_size.value <= 0)
        return fail(Status::invalid);
    if (!complete)
        return fail(Status::unavailable);
    if (view_.quotes) {
        if (view_.end.value > UINT64_MAX - cadence_.value || previous_.stamp.sequence == UINT64_MAX)
            return fail(Status::overflow);
        if (m.available.value != view_.end.value + cadence_.value ||
            o.stamp.sequence != previous_.stamp.sequence + 1 || event <= accepted_event_ ||
            m.sequence <= source_sequence_)
            return fail(Status::gap);
    } else if (m.available != first_)
        return fail(Status::gap);
    auto sequence = view_.export_sequence, feed = view_.feed_sequence;
    std::uint64_t volume{}, exchange{};
    for (std::size_t n = 0; n < m.count; ++n) {
        const auto& e = m.events[n];
        const lob::domain::SourceIdentity source{e.feed_id, e.channel_id, e.session_id,
                                                 e.trading_day};
        if (e.schema_version != 2 || source != bridge_.source || !e.kinetic_sequence ||
            (sequence && (sequence == UINT64_MAX || e.kinetic_sequence != sequence + 1)))
            return fail(Status::gap);
        sequence = e.kinetic_sequence;
        if (e.record_type == static_cast<std::uint8_t>(core::InterpretationRecordType::Control)) {
            if (view_.quotes || n != 0 ||
                e.control_kind !=
                    static_cast<std::uint8_t>(core::InterpretationControlKind::SnapshotReady))
                return fail(Status::unavailable);
            feed = e.feed_sequence;
            continue;
        }
        if (e.record_type !=
                static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent) ||
            e.validity != static_cast<std::uint8_t>(lob::domain::StateValidity::Valid) ||
            e.transition_status !=
                static_cast<std::uint8_t>(lob::domain::TransitionStatus::Applied) ||
            e.instrument_id != bridge_.source_instrument || !e.feed_sequence ||
            (feed && (feed == UINT64_MAX || e.feed_sequence != feed + 1)))
            return fail(Status::invalid);
        feed = e.feed_sequence;
        if (e.exchange_timestamp > m.available.value ||
            (view_.quotes && e.exchange_timestamp <= view_.end.value) ||
            (exchange && e.exchange_timestamp < exchange))
            return fail(Status::future);
        exchange = e.exchange_timestamp;
        using K = lob::domain::EventKind;
        const auto k = static_cast<K>(e.event_type);
        if (k != K::AddOrder && k != K::ReplaceOrder && k != K::ExecuteOrder &&
            k != K::CancelOrder && k != K::DeleteOrder)
            return fail(Status::unsupported);
        if (k == K::ExecuteOrder) {
            const auto flag =
                static_cast<std::uint32_t>(core::InterpretationEventFlag::HasQuantity);
            if (!(e.flags & flag) || !e.quantity)
                return fail(Status::invalid);
            if (e.quantity > static_cast<std::uint64_t>(INT64_MAX) - volume)
                return fail(Status::overflow);
            volume += e.quantity;
        }
    }
    if (!exchange || exchange != o.stamp.exchange.value)
        return fail(Status::incompatible);
    if (view_.quotes == UINT64_MAX || volume > UINT64_MAX - view_.volume)
        return fail(Status::overflow);
    if (!view_.quotes) {
        p.input.kind = SourceKind::risk_restart;
        p.input.risk_interval_begin = {};
    } else {
        p.input.risk_interval_volume = {static_cast<std::int64_t>(volume)};
        p.input.risk_volume_complete = true;
        ++view_.samples;
        view_.volume += volume;
    }
    ++view_.quotes;
    view_.end = m.available;
    view_.export_sequence = sequence;
    view_.feed_sequence = feed;
    previous_ = o;
    accepted_event_ = event;
    source_sequence_ = m.sequence;
    last_hash_ = digest;
    last_complete_ = complete;
    p.status = Status::ok;
    return p;
}
} // namespace research::native_risk
