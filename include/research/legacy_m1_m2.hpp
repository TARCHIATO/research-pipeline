#pragma once
#include "core/InterpretationExport.h"
#include "kinetic/contract/CanonicalRecord.h"
#include "research/ledger.hpp"
#include <limits>

namespace research {
struct BridgeConfig final {
    lob::domain::SourceIdentity source{};
    Identity destination{};
    std::uint32_t source_instrument{};
    Price tick_size{};
    Quantity lot_size{};
    bool require_durable_commit{};
    Ticks price_origin{}; // frozen origin, never recentered without a new generation
};
struct BridgedRecord final {
    kinetic::contract::CanonicalRecord record{};
    Identity identity{};
    std::uint64_t source_export_sequence{};
    Time available{};
    bool durably_committed{};
    bool visible_in_grid{};
};
// Cold bootstrap requires an empty, valid M1 book before the first exported
// order event. Only Add/Cancel/Execute/Delete are supported in this increment.
// Other events fail closed; replacing an order is NOT approximated by Add.
class M1M2Bridge final {
    struct RestingOrder final {
        std::int32_t price_ticks{};
        std::uint64_t remaining{};
        kinetic::contract::Side side{};
    };
    BridgeConfig config_{};
    FixedTable<RestingOrder, 4096> resting_{};
    std::uint64_t source_sequence_{}, sequence_{};
    Status fault_{Status::ok};

  public:
    explicit M1M2Bridge(BridgeConfig c) noexcept : config_(c) {}
    [[nodiscard]] Result<BridgedRecord> adapt(const core::InterpretationEvent& e,
                                              Time available) noexcept {
        const auto fail = [&](Status s) noexcept -> Result<BridgedRecord> {
            fault_ = s;
            return {{}, s};
        };
        if (fault_ != Status::ok)
            return {{}, fault_};
        if (config_.destination.session == 0 || config_.destination.generation == 0 ||
            config_.destination.instrument == 0 || config_.tick_size.value <= 0 ||
            config_.lot_size.value <= 0)
            return fail(Status::invalid);
        if (e.schema_version != 2 ||
            e.record_type !=
                static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent) ||
            e.validity != static_cast<std::uint8_t>(lob::domain::StateValidity::Valid) ||
            e.transition_status !=
                static_cast<std::uint8_t>(lob::domain::TransitionStatus::Applied) ||
            (config_.require_durable_commit && e.commit_succeeded == 0))
            return fail(Status::invalid);
        const lob::domain::SourceIdentity source{e.feed_id, e.channel_id, e.session_id,
                                                 e.trading_day};
        if (source != config_.source || e.instrument_id != config_.source_instrument)
            return fail(Status::incompatible);
        if (e.kinetic_sequence == 0 ||
            source_sequence_ == std::numeric_limits<std::uint64_t>::max() ||
            e.kinetic_sequence != source_sequence_ + 1)
            return fail(Status::gap);
        if (e.order_id == 0 || (e.flags & static_cast<std::uint32_t>(
                                              core::InterpretationEventFlag::HasInstrument)) == 0)
            return fail(Status::invalid);
        kinetic::contract::CanonicalRecord r{};
        switch (static_cast<lob::domain::EventKind>(e.event_type)) {
        case lob::domain::EventKind::AddOrder:
            r.event_type = kinetic::contract::EventType::Add;
            break;
        case lob::domain::EventKind::CancelOrder:
            r.event_type = kinetic::contract::EventType::Cancel;
            break;
        case lob::domain::EventKind::ExecuteOrder:
            r.event_type = kinetic::contract::EventType::Execute;
            break;
        case lob::domain::EventKind::DeleteOrder:
            r.event_type = kinetic::contract::EventType::Delete;
            break;
        default:
            return fail(Status::unsupported);
        }
        if (e.side == 1)
            r.side = kinetic::contract::Side::Bid;
        else if (e.side == 2)
            r.side = kinetic::contract::Side::Ask;
        else
            return fail(Status::invalid);
        if (r.event_type == kinetic::contract::EventType::Add) {
            const auto price_flags =
                static_cast<std::uint32_t>(core::InterpretationEventFlag::HasPrice) |
                static_cast<std::uint32_t>(core::InterpretationEventFlag::HasPriceScale);
            if ((e.flags & price_flags) != price_flags || e.price_ticks <= 0 || e.price_scale > 18)
                return fail(Status::invalid);
            auto micro = e.price_ticks;
            for (unsigned i = e.price_scale; i < 6; ++i)
                if (!checked_mul(micro, 10, micro))
                    return fail(Status::overflow);
            for (unsigned i = 6; i < e.price_scale; ++i) {
                if (micro % 10 != 0)
                    return fail(Status::invalid);
                micro /= 10;
            }
            const auto ticks = to_ticks_exact({micro}, config_.tick_size);
            if (!ticks)
                return fail(ticks.status);
            std::int64_t relative{};
            if (!checked_sub(ticks.value.value, config_.price_origin.value, relative) ||
                relative > std::numeric_limits<std::int32_t>::max() ||
                relative < std::numeric_limits<std::int32_t>::min())
                return fail(Status::overflow);
            r.price_ticks = static_cast<std::int32_t>(relative);
            if (resting_.find(e.order_id) != nullptr)
                return fail(Status::conflict);
            if (!resting_.has_room())
                return fail(Status::capacity);
        }
        if (e.quantity > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return fail(Status::overflow);
        const auto lots = to_lots_exact({static_cast<std::int64_t>(e.quantity)}, config_.lot_size);
        if (!lots || lots.value.value <= 0)
            return fail(Status::invalid);
        r.size_lots = static_cast<std::uint64_t>(lots.value.value);
        RestingOrder* prior = nullptr;
        if (r.event_type != kinetic::contract::EventType::Add) {
            prior = resting_.find(e.order_id);
            if (!prior || prior->remaining == 0)
                return fail(Status::unknown_order);
            if (prior->side != r.side || r.size_lots > prior->remaining)
                return fail(Status::invalid);
            if (r.event_type == kinetic::contract::EventType::Delete &&
                r.size_lots != prior->remaining)
                return fail(Status::invalid);
            r.price_ticks = prior->price_ticks; // cancel/execute use RESTING price, not trade price
        }
        r.flags = kinetic::contract::FlagPriceRelative;
        if (sequence_ >= kinetic::contract::kSequenceNone - 1)
            return fail(Status::overflow);
        r.kinetic_sequence = sequence_ + 1;
        r.feed_sequence = e.feed_sequence;
        r.instrument_id = config_.destination.instrument;
        r.order_id = e.order_id;
        r.receive_ts_ns = available.value;
        r.engine_pub_ts_ns = available.value;
        if (!kinetic::contract::validate(r))
            return fail(Status::invalid);
        if (prior)
            prior->remaining -= r.size_lots;
        else if (!resting_.insert(e.order_id, {r.price_ticks, r.size_lots, r.side}))
            return fail(Status::capacity);
        source_sequence_ = e.kinetic_sequence;
        sequence_ = r.kinetic_sequence;
        return {{r, config_.destination, e.kinetic_sequence, available, e.commit_succeeded != 0,
                 r.price_ticks >= -128 && r.price_ticks <= 127},
                Status::ok};
    }
};
} // namespace research
