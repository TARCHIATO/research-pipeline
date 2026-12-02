#include "research/native_scenario.hpp"
#include <type_traits>
namespace research::native_scenario {
lob::domain::SourceContext Emitter::context(Time t) {
    return {source_,
            lob::domain::FeedSequence{++feed_},
            lob::domain::ExchangeTimestamp{t.value},
            lob::domain::CaptureTimestamp{t.value + 1},
            lob::domain::ReceiveTimestamp{t.value + 2},
            lob::domain::VenueInstrumentId{7},
            lob::domain::VenueTrackingNumber{1}};
}
void Emitter::apply(const lob::domain::NormalizedEvent& e, bool exported) {
    const auto old = book_.order_view(
        std::visit(
            [](const auto& payload) -> lob::domain::OrderId {
                using P = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<P, lob::domain::ExecuteOrderEvent> ||
                              std::is_same_v<P, lob::domain::CancelOrderEvent> ||
                              std::is_same_v<P, lob::domain::DeleteOrderEvent>)
                    return payload.order_id;
                else if constexpr (std::is_same_v<P, lob::domain::ReplaceOrderEvent>)
                    return payload.original_order_id;
                else
                    return lob::domain::OrderId{};
            },
            e.payload)
            .value());
    const auto result = book_.apply(e);
    const bool exported_ok =
        !exported || (result.status() == lob::domain::TransitionStatus::Applied &&
                      gate_.publish_applied(e, book_.validity(), old));
    if (result.status() != lob::domain::TransitionStatus::Applied || !exported_ok) {
        poisoned_ = true;
        throw std::runtime_error(
            "scenario M1 transition/export kind=" +
            std::to_string(static_cast<unsigned>(e.kind())) + " feed=" + std::to_string(feed_) +
            " status=" + std::to_string(static_cast<unsigned>(result.status())) +
            " export=" + std::to_string(exported_ok));
    }
}
core::InterpretationEvent Emitter::consume() {
    core::InterpretationEvent e{};
    if (!gate_.try_consume(e)) {
        poisoned_ = true;
        throw std::runtime_error("scenario native export missing");
    }
    e.producer_timestamp_ns = 0;
    return e;
}
Emitter::Emitter(PublicId id) : id_(id), source_(native_protocol::profile().native.bridge.source) {
    if (!valid(id))
        throw std::invalid_argument("scenario public emitter identity");
    using namespace lob::domain;
    if (!directory_.register_instrument(7, "TEST    ", 1, 'T'))
        throw std::runtime_error("scenario directory");
    apply({context({id.epoch.value - 10}),
           InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("TEST"), 4,
                                    lob::domain::Quantity{1}}},
          false);
    apply({context({id.epoch.value - 9}), SessionEvent{SessionEventCode::StartOfMarketHours}},
          false);
    apply({context({id.epoch.value - 8}),
           TradingStatusEvent{InstrumentId{0}, TradingStatus::Trading, {}}},
          false);
    bid_id_ = next_id_++;
    ask_id_ = next_id_++;
    apply({context({id.epoch.value - 2}),
           AddOrderEvent{InstrumentId{0}, OrderId{bid_id_}, lob::domain::Side::Buy,
                         lob::domain::Quantity{1000}, *lob::domain::Price::from(999900, 4),
                         std::nullopt}},
          true);
    apply({context({id.epoch.value - 1}),
           AddOrderEvent{InstrumentId{0}, OrderId{ask_id_}, lob::domain::Side::Sell,
                         lob::domain::Quantity{100}, *lob::domain::Price::from(1000100, 4),
                         std::nullopt}},
          true);
    core::InterpretationEvent ignored{};
    while (gate_.try_consume(ignored)) {
    }
}
SourceInput Emitter::snapshot() {
    if (snapshotted_ || poisoned_)
        throw std::logic_error("scenario snapshot state");
    SourceInput i{};
    i.kind = SourceKind::clocked_snapshot;
    i.available = {id_.epoch.value + 204};
    i.observed = {id_.epoch.value - 1};
    if (!gate_.export_snapshot(book_, directory_, i.snapshot)) {
        poisoned_ = true;
        throw std::runtime_error("scenario snapshot");
    }
    marker_ = consume();
    i.clock = {1, 77, 1, i.available, 1, {}};
    i.clock.raw_source[0] = {i.observed.value - 999900};
    snapshotted_ = true;
    return i;
}
core::InterpretationEvent Emitter::execute(bool bid, std::uint64_t quantity, Time t) {
    using namespace lob::domain;
    const auto id = bid ? bid_id_ : ask_id_;
    apply({context(t), ExecuteOrderEvent{OrderId{id}, lob::domain::Quantity{quantity},
                                         MatchId{next_id_++}, std::nullopt}},
          true);
    (bid ? bid_size_ : ask_size_) -= quantity;
    return consume();
}
core::InterpretationEvent Emitter::replace(bool bid, std::int64_t ticks, std::uint64_t quantity,
                                           Time t) {
    using namespace lob::domain;
    auto& id = bid ? bid_id_ : ask_id_;
    auto& size = bid ? bid_size_ : ask_size_;
    const auto replacement = next_id_++;
    const auto price = lob::domain::Price::from(ticks * 100, 4);
    if (!price)
        throw std::logic_error("scenario native price");
    if (size)
        apply({context(t), ReplaceOrderEvent{OrderId{id}, OrderId{replacement},
                                             lob::domain::Quantity{quantity}, *price}},
              true);
    else
        apply({context(t), AddOrderEvent{InstrumentId{0}, OrderId{replacement},
                                         bid ? lob::domain::Side::Buy : lob::domain::Side::Sell,
                                         lob::domain::Quantity{quantity}, *price, std::nullopt}},
              true);
    id = replacement;
    size = quantity;
    return consume();
}
SourceInput Emitter::append(const Quote& q) {
    if (!snapshotted_ || poisoned_)
        throw std::logic_error("scenario emitter state");
    if (!valid(q) || q.tick != next_ ||
        q.event.value != id_.epoch.value + static_cast<std::uint64_t>(next_) * cadence ||
        q.executed_bid > bid_size_ || q.executed_ask > ask_size_)
        throw std::invalid_argument("scenario observable quote");
    SourceInput i{};
    i.kind = SourceKind::clocked_batch;
    i.available = q.available;
    i.publish = true;
    std::uint64_t sub{};
    if (next_ == 0)
        i.events[i.count++] = marker_;
    if (q.executed_bid)
        i.events[i.count++] = execute(true, q.executed_bid, {q.event.value + sub++});
    if (q.executed_ask)
        i.events[i.count++] = execute(false, q.executed_ask, {q.event.value + sub++});
    i.events[i.count++] = replace(true, q.bid, q.bid_size, {q.event.value + sub++});
    i.events[i.count++] = replace(false, q.ask, q.ask_size, {q.event.value + sub++});
    i.clock = {1, 77, 1, i.available, i.count, {}};
    for (std::size_t n = 0; n < i.count; ++n)
        if (i.events[n].record_type ==
            static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent))
            i.clock.raw_source[n] = {i.events[n].exchange_timestamp - 999900};
    ++next_;
    return i;
}
} // namespace research::native_scenario
