#include "FilteredMartingaleEngine.h"
#include "core/InterpretationExport.h"
#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/pipeline/KineticPipeline.h"
#include "klsv/KLSVParams.hpp"
#include "research/build.hpp"
#include "research/legacy_m1_m2.hpp"
#include "research/legacy_m5.hpp"
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
} // namespace
int main() {
    try {
        // Native M1 apply/export, M2 contract validation, M3 warm-up, M4 parameter
        // validation, M5 guarded rate. This is linkage/interface qualification,
        // not a claim of an economically integrated five-module strategy.
        using namespace lob::domain;
        const auto session = SessionId::from_text("DEVREP0001");
        const auto symbol = Symbol::from("TEST");
        const auto price = Price::from(1'000'000, 4);
        require(session && symbol && price, "M1 typed values");
        const auto context = [&](std::uint64_t n) {
            return SourceContext{{FeedId{7}, ChannelId{3}, *session, TradingDay{20261107}},
                                 FeedSequence{n},
                                 ExchangeTimestamp{n * 100},
                                 CaptureTimestamp{n * 1000},
                                 ReceiveTimestamp{n * 2000},
                                 VenueInstrumentId{7},
                                 VenueTrackingNumber{1}};
        };
        LobEngine m1(32, 32);
        const NormalizedEvent directory{
            context(1), InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4,
                                                 Quantity{1}}};
        require(m1.apply(directory).status() == TransitionStatus::Applied, "M1 directory");
        const NormalizedEvent start{context(2), SessionEvent{SessionEventCode::StartOfMarketHours}};
        require(m1.apply(start).status() == TransitionStatus::Applied, "M1 session");
        const NormalizedEvent add{context(3), AddOrderEvent{InstrumentId{0}, OrderId{42}, Side::Buy,
                                                            Quantity{100}, *price, std::nullopt}};
        require(m1.apply(add).status() == TransitionStatus::Applied, "M1 add");
        core::InterpretationExportGate gate({true, 8, 2, true, true, true});
        require(gate.publish_applied(add, m1.validity()), "M1 export");
        core::InterpretationEvent exported{};
        require(gate.try_consume(exported) && exported.quantity == 100, "M1 export record");
        const research::BridgeConfig bridge_config{
            context(1).source, {1, 1, 1}, 0, {10'000}, {1}, false, {9'999}};
        research::M1M2Bridge bridge(bridge_config);
        const auto bridged = bridge.adapt(exported, {10'000});
        require(bridged && bridged.value.record.price_ticks == 1 && bridged.value.visible_in_grid &&
                    !bridged.value.durably_committed,
                "M1 decimal mantissa converted to M2 ticks");
        kinetic::pde::PdeParameters parameters{};
        parameters.dx = 1;
        parameters.viscosity = 0;
        kinetic::pipeline::KineticPipeline<32> m2(parameters);
        require(m2.processEvent(1, bridged.value.record, 10'000).status ==
                    kinetic::pipeline::ProcessStatus::Applied,
                "M1 to M2 native pipeline");
        require(m2.shadow().quantity(42) == 100 && m2.features().bid_depth == 100,
                "M2 native depth");
        const auto previous = m1.order_view(42);
        const NormalizedEvent cancel{context(4), CancelOrderEvent{OrderId{42}, Quantity{25}}};
        require(m1.apply(cancel).status() == TransitionStatus::Applied, "M1 cancel");
        require(gate.publish_applied(cancel, m1.validity(), previous), "M1 cancel export");
        core::InterpretationEvent reduction{};
        require(gate.try_consume(reduction), "M1 cancel consume");
        const auto bridged_cancel = bridge.adapt(reduction, {11'000});
        require(bridged_cancel && m2.processEvent(1, bridged_cancel.value.record, 11'000).status ==
                                      kinetic::pipeline::ProcessStatus::Applied,
                "M1 cancel to M2");
        require(m2.shadow().quantity(42) == 75 && m2.features().bid_depth == 75 &&
                    m2.grid().massAt(1) == 75,
                "M1 M2 quantities reconcile");
        auto reject_case = [&](core::InterpretationEvent value, research::Status expected) {
            research::M1M2Bridge candidate(bridge_config);
            require(candidate.adapt(value, {10'000}).status == expected,
                    "M1 M2 boundary rejection");
            require(!candidate.adapt(exported, {11'000}), "Bridge fault must remain latched");
        };
        auto changed = exported;
        changed.price_ticks += 1;
        reject_case(changed, research::Status::invalid);
        changed = exported;
        changed.kinetic_sequence = 2;
        reject_case(changed, research::Status::gap);
        changed = exported;
        changed.event_type = static_cast<std::uint8_t>(EventKind::ReplaceOrder);
        reject_case(changed, research::Status::unsupported);
        changed = exported;
        changed.quantity = std::numeric_limits<std::uint64_t>::max();
        reject_case(changed, research::Status::overflow);
        auto durable_config = bridge_config;
        durable_config.require_durable_commit = true;
        research::M1M2Bridge durable(durable_config);
        require(!durable.adapt(exported, {10'000}), "In-memory apply is not a durable commit");
        auto m3 = std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>();
        const macro_scale_bridge::KineticState state{.mid_price = 100,
                                                     .rho_bid = 2,
                                                     .rho_ask = 2,
                                                     .tr_sigma_lob = 1,
                                                     .implied_vol = .2,
                                                     .timestamp_ns = 1000};
        const auto macro = m3->on_tick(state);
        require(macro.status == macro_scale_bridge::EngineStatus::NOT_READY,
                "M3 warm-up must not become alpha");
        const klsv::KLSVParams m4{
            {100, 100, 1, .01}, {.04, 2, .04, .3, -.5}, {.2, .01, 1, .01, 2}, {30, 20, 10, 400, 2}};
        m4.validate();
        require(m4.resolved_s_max() == 400, "M4 linked parameter validation");
        const kinetic_hjb::EngineConfig config{.eta_0 = 1,
                                               .alpha = 0,
                                               .risk_aversion = .01,
                                               .time_horizon_seconds = 10,
                                               .terminal_penalty = 1,
                                               .rho_min = .1,
                                               .eta_min = .1,
                                               .eta_max = 10,
                                               .max_state_age_ns = 1000};
        research::GuardedM5<> m5(config);
        const kinetic_hjb::KineticState ks{
            .rho_lob = 1, .trace_sigma_lob = 0, .macro_volatility = .1, .timestamp_ns = 100};
        require(m5.update(ks, {100}) == kinetic_hjb::UpdateResult::published, "M5 update");
        const auto zero = m5.rate(0, 0, {100});
        require(zero && zero.value.optimal_rate == 0, "M5 zero inventory baseline");
        require(m5.rate(10, 0, {1101}).status == research::Status::stale,
                "M5 consumer freshness timer");
        auto bad = ks;
        bad.timestamp_ns = 200;
        require(m5.update(bad, {150}) == kinetic_hjb::UpdateResult::future_timestamp,
                "M5 rejected update");
        require(m5.rate(10, 0, {150}).status == research::Status::unavailable,
                "M5 stale snapshot must be disabled");
        std::cout << "Five frozen modules linked and probed; M5 stale/rejected snapshot guard "
                     "passed.\nSource "
                  << research::source_hash << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
