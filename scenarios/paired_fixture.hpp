#pragma once
#include "native_fixture.hpp"
#include "research/unit_transform.hpp"
namespace research::qualification {
inline SourceConfig paired_config(bool parent) {
    SourceConfig c{native_core_config(), native_composer_config()};
    auto& a = c.account;
    a.quantity_step = {4};
    a.forecast.imbalance_coefficient = .04;
    a.target.risk_aversion = 1;
    a.target.limit = {40};
    a.risk.max_position = {40};
    a.tracking.max_child = {12};
    a.capital.max_short = {40};
    a.capital.price_stress_ppm = 20000;
    a.fee_per_asset = {1600};
    a.accounting = {7, 8, 9};
    if (parent) {
        a.tracking.mode = Mode::parent_execution;
        a.parent.source = 8;
    }
    c.native.bridge.tick_size = c.native.units.tick = {20000};
    c.native.bridge.price_origin = {5000};
    c.native.bridge.lot_size = c.native.units.lot = {8};
    c.native.hjb.eta_0 = .002;
    c.native.units.experiment = 100;
    return c;
}
class PairedOwner final {
    LobEngine book_{64, 64};
    protocol::StockDirectory directory_{};
    core::InterpretationExportGate gate_{{true, 64, 2, true, true, true, true, true}};
    lob::domain::SourceIdentity source_{};
    std::uint64_t feed_{}, id_{100}, bid_{}, ask_{};
    Time latest_{};
    lob::domain::SourceContext context(Time t) {
        return {source_,
                lob::domain::FeedSequence{++feed_},
                lob::domain::ExchangeTimestamp{t.value},
                lob::domain::CaptureTimestamp{t.value + 1},
                lob::domain::ReceiveTimestamp{t.value + 2},
                lob::domain::VenueInstrumentId{7},
                lob::domain::VenueTrackingNumber{1}};
    }
    template <class T> void apply(T payload, Time t, bool publish) {
        const lob::domain::NormalizedEvent event{context(t), payload};
        if (book_.apply(event).status() != lob::domain::TransitionStatus::Applied ||
            (publish && !gate_.publish_applied(event, book_.validity())))
            throw std::runtime_error("Paired M1 apply");
        latest_ = t;
    }

  public:
    PairedOwner(const SourceConfig& c, UnitTransform scale, Time epoch = {1'000'000'000})
        : source_(c.native.bridge.source) {
        using namespace lob::domain;
        const auto quantity = exact_scale(1, scale.quantity);
        const auto round = exact_scale(4, scale.quantity);
        if (!round || !directory_.register_instrument(7, "UNITTEST",
                                                      static_cast<std::uint32_t>(round.value), 'T'))
            throw std::runtime_error("Paired directory");
        (void)quantity;
        apply(
            InstrumentDirectoryEvent{
                InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("UNITTEST"), 6,
                lob::domain::Quantity{static_cast<std::uint64_t>(round.value)}},
            {epoch.value - 10}, false);
        apply(SessionEvent{SessionEventCode::StartOfMarketHours}, {epoch.value - 9}, false);
        apply(TradingStatusEvent{InstrumentId{0}, TradingStatus::Trading, {}}, {epoch.value - 8},
              false);
        for (const bool buy : {true, false}) {
            research::Event raw{};
            raw.kind = research::EventKind::observation;
            raw.observation.bid = {99'980'000};
            raw.observation.ask = {100'020'000};
            raw.observation.bid_size = {1024};
            raw.observation.ask_size = {96};
            const auto transformed = rescale_event(raw, scale);
            if (!transformed)
                throw std::runtime_error("Paired initial conversion");
            auto& key = buy ? bid_ : ask_;
            key = id_++;
            apply(AddOrderEvent{InstrumentId{0}, OrderId{key},
                                buy ? lob::domain::Side::Buy : lob::domain::Side::Sell,
                                lob::domain::Quantity{static_cast<std::uint64_t>(
                                    buy ? transformed.value.observation.bid_size.value
                                        : transformed.value.observation.ask_size.value)},
                                *lob::domain::Price::from(
                                    buy ? transformed.value.observation.bid.value
                                        : transformed.value.observation.ask.value,
                                    6),
                                std::nullopt},
                  {buy ? epoch.value - 1 : epoch.value}, true);
        }
        core::InterpretationEvent ignored{};
        while (gate_.try_consume(ignored)) {
        }
    }
    bool snapshot(NativeSnapshot<64>& s) {
        return gate_.export_snapshot(book_, directory_, s);
    }
    Time latest() const noexcept {
        return latest_;
    }
    core::InterpretationEvent consume() {
        core::InterpretationEvent e{};
        if (!gate_.try_consume(e))
            throw std::runtime_error("Paired missing export");
        return e;
    }
    core::InterpretationEvent replace(bool buy, research::Price price, research::Quantity qty,
                                      Time t) {
        using namespace lob::domain;
        auto& key = buy ? bid_ : ask_;
        const auto previous = book_.order_view(key);
        const auto next = id_++;
        const NormalizedEvent event{
            context(t),
            ReplaceOrderEvent{OrderId{key}, OrderId{next},
                              lob::domain::Quantity{static_cast<std::uint64_t>(qty.value)},
                              *lob::domain::Price::from(price.value, 6)}};
        if (book_.apply(event).status() != TransitionStatus::Applied ||
            !gate_.publish_applied(event, book_.validity(), previous))
            throw std::runtime_error("Paired replace");
        key = next;
        latest_ = t;
        return consume();
    }
};
} // namespace research::qualification
