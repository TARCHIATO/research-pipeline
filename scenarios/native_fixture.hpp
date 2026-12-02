#pragma once
#include "research/native_composer.hpp"
namespace research::qualification {
inline BridgeConfig native_bridge_config() {
    return {{lob::domain::FeedId{7}, lob::domain::ChannelId{3},
             *lob::domain::SessionId::from_text("DEVREP0006"), lob::domain::TradingDay{20261108}},
            {1, 1, 1},
            0,
            {10'000},
            {1},
            false,
            {10'000}};
}
inline PipelineConfig native_core_config() {
    PipelineConfig c{};
    c.forecast.imbalance_coefficient = .1;
    c.target.limit = {10};
    c.risk.max_position = {10};
    c.risk.max_top_participation = .5;
    c.tracking.max_child = {3};
    c.native_control = {true, 6, {20'000'000}, {1'000'000'000}};
    c.capital = {true, {0}, {0}, 1'000'000, 500'000, 1000, 0};
    return c;
}
inline NativeComposerConfig native_composer_config() {
    NativeComposerConfig c{};
    c.bridge = native_bridge_config();
    c.units = {1,
               6,
               {1, 1, 1},
               {10'000},
               {1},
               256,
               {5'896'800},
               {10},
               {20'000'000},
               true,
               dimensional::StressConvention::dimensionless_diagnostic};
    c.macro.tau_min_ms = c.macro.tau_max_ms = 128;
    c.hjb = {.eta_0 = .02,
             .alpha = 0,
             .risk_aversion = .01,
             .time_horizon_seconds = 1,
             .terminal_penalty = .1,
             .rho_min = .1,
             .eta_min = .0001,
             .eta_max = 100,
             .max_state_age_ns = 20'000'000};
    c.window = {{1'000'000}, 2, 1e-8};
    c.action_step = {1'000'000'000};
    c.control_source = 6;
    return c;
}
// Deterministic synthetic owner. The native snapshot/export API is exercised;
// no reconstructed view or invented fill is smuggled through the source book.
class NativeFixture final {
    std::uint64_t feed_{}, next_id_{100}, bid_id_{}, ask_id_{};
    Time latest_{};
    lob::domain::SourceIdentity source_identity_{};
    template <class Payload> void initial(Payload payload, Time time, bool export_record) {
        lob::domain::NormalizedEvent event{context(time), payload};
        if (m1.apply(event).status() != lob::domain::TransitionStatus::Applied)
            throw std::runtime_error("M1 fixture initial apply");
        if (export_record && !gate.publish_applied(event, m1.validity()))
            throw std::runtime_error("M1 fixture initial export");
        latest_ = time;
    }
    [[nodiscard]] lob::domain::SourceContext context(Time time) {
        return {source_identity_,
                lob::domain::FeedSequence{++feed_},
                lob::domain::ExchangeTimestamp{time.value},
                lob::domain::CaptureTimestamp{time.value + 1},
                lob::domain::ReceiveTimestamp{time.value + 2},
                lob::domain::VenueInstrumentId{7},
                lob::domain::VenueTrackingNumber{1}};
    }

  public:
    LobEngine m1{64, 64};
    protocol::StockDirectory directory{};
    core::InterpretationExportGate gate{{true, 64, 2, true, true, true, true, true}};
    explicit NativeFixture(lob::domain::SourceIdentity identity = native_bridge_config().source,
                           Time epoch = {1'000'000'000})
        : source_identity_(identity) {
        using namespace lob::domain;
        if (!directory.register_instrument(7, "TEST    ", 1, 'T'))
            throw std::runtime_error("Directory fixture");
        initial(InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7},
                                         *Symbol::from("TEST"), 4, lob::domain::Quantity{1}},
                {epoch.value - 10}, false);
        initial(SessionEvent{SessionEventCode::StartOfMarketHours}, {epoch.value - 9}, false);
        initial(TradingStatusEvent{InstrumentId{0}, TradingStatus::Trading, {}}, {epoch.value - 8},
                false);
        bid_id_ = next_id_++;
        ask_id_ = next_id_++;
        initial(AddOrderEvent{InstrumentId{0}, OrderId{bid_id_}, lob::domain::Side::Buy,
                              lob::domain::Quantity{1000}, *lob::domain::Price::from(999900, 4),
                              std::nullopt},
                {epoch.value - 1}, true);
        initial(AddOrderEvent{InstrumentId{0}, OrderId{ask_id_}, lob::domain::Side::Sell,
                              lob::domain::Quantity{100}, *lob::domain::Price::from(1000100, 4),
                              std::nullopt},
                epoch, true);
        core::InterpretationEvent ignored{};
        while (gate.try_consume(ignored)) {
        }
    }
    template <std::size_t Capacity> bool snapshot(NativeSnapshot<Capacity>& capture) {
        return gate.export_snapshot(m1, directory, capture);
    }
    [[nodiscard]] Time latest() const noexcept {
        return latest_;
    }
    [[nodiscard]] core::InterpretationEvent consume() {
        core::InterpretationEvent out{};
        if (!gate.try_consume(out))
            throw std::runtime_error("Missing native export");
        return out;
    }
    [[nodiscard]] core::InterpretationEvent replace(bool bid, std::int64_t economic_ticks,
                                                    std::uint64_t quantity, Time time) {
        using namespace lob::domain;
        auto& id = bid ? bid_id_ : ask_id_;
        const auto old = m1.order_view(id);
        const auto replacement = next_id_++;
        const NormalizedEvent event{
            context(time),
            ReplaceOrderEvent{OrderId{id}, OrderId{replacement}, lob::domain::Quantity{quantity},
                              *lob::domain::Price::from(economic_ticks * 100, 4)}};
        if (m1.apply(event).status() != TransitionStatus::Applied ||
            !gate.publish_applied(event, m1.validity(), old))
            throw std::runtime_error("M1 replace fixture");
        id = replacement;
        latest_ = time;
        return consume();
    }
    [[nodiscard]] core::InterpretationEvent cancel(bool bid, std::uint64_t quantity, Time time) {
        using namespace lob::domain;
        const auto id = bid ? bid_id_ : ask_id_;
        const auto old = m1.order_view(id);
        const NormalizedEvent event{context(time),
                                    CancelOrderEvent{OrderId{id}, lob::domain::Quantity{quantity}}};
        if (m1.apply(event).status() != TransitionStatus::Applied ||
            !gate.publish_applied(event, m1.validity(), old))
            throw std::runtime_error("M1 cancel fixture");
        latest_ = time;
        return consume();
    }
    [[nodiscard]] core::InterpretationEvent erase(bool bid, Time time) {
        using namespace lob::domain;
        const auto id = bid ? bid_id_ : ask_id_;
        const auto old = m1.order_view(id);
        const NormalizedEvent event{context(time), DeleteOrderEvent{OrderId{id}}};
        if (m1.apply(event).status() != TransitionStatus::Applied ||
            !gate.publish_applied(event, m1.validity(), old))
            throw std::runtime_error("M1 delete fixture");
        latest_ = time;
        return consume();
    }
    [[nodiscard]] core::InterpretationEvent execute(bool bid, std::uint64_t quantity, Time time) {
        using namespace lob::domain;
        const auto id = bid ? bid_id_ : ask_id_;
        const auto old = m1.order_view(id);
        const NormalizedEvent event{context(time), ExecuteOrderEvent{
            OrderId{id}, lob::domain::Quantity{quantity}, MatchId{next_id_++}, std::nullopt}};
        if (m1.apply(event).status() != TransitionStatus::Applied ||
            !gate.publish_applied(event, m1.validity(), old))
            throw std::runtime_error("M1 execute fixture");
        latest_ = time;
        return consume();
    }
    [[nodiscard]] core::InterpretationEvent add_level(bool bid, std::int64_t ticks,
                                                     std::uint64_t quantity, Time time) {
        using namespace lob::domain;
        initial(AddOrderEvent{InstrumentId{0}, OrderId{next_id_++},
            bid ? lob::domain::Side::Buy : lob::domain::Side::Sell,
            lob::domain::Quantity{quantity}, *lob::domain::Price::from(ticks * 100, 4),
            std::nullopt}, time, true);
        return consume();
    }
    [[nodiscard]] core::InterpretationEvent status(lob::domain::TradingStatus state, Time time) {
        initial(lob::domain::TradingStatusEvent{lob::domain::InstrumentId{0}, state, {}}, time,
                true);
        return consume();
    }
    [[nodiscard]] std::uint64_t bid_id() const noexcept {
        return bid_id_;
    }
};
} // namespace research::qualification
