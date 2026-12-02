#include "../scenarios/learned_actor_fixture.hpp"
#include "research/build.hpp"
#include "research/native_actor.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
using namespace research;
namespace na = research::native_actor;
struct Trace {
    std::ostream& stream;
    unsigned actor{};
    bool failed{};
    static void observe(void* p, const na::Record& r) noexcept {
        auto& t = *static_cast<Trace*>(p);
        auto& o = t.stream;
        const auto& s = r.state;
        const auto& q = r.quote;
        try {
            o << t.actor << ',' << static_cast<unsigned>(r.kind) << ',' << r.at.value << ','
              << q.tick << ',' << static_cast<unsigned>(q.segment) << ',' << q.available.value
              << ',' << q.bid << ',' << q.ask << ',' << q.bid_size << ',' << q.ask_size << ','
              << q.executed_bid + q.executed_ask << ',' << r.order << ','
              << static_cast<unsigned>(r.side) << ',' << r.quantity.value << ',' << r.price.value
              << ',' << r.fee.value << ',' << s.quotes << ',' << s.submits << ',' << s.settlements
              << ',' << s.filled << ',' << s.source_inputs << ',' << s.events << ','
              << s.risk_version << ',' << s.cancel_requests << ',' << s.declined << ','
              << s.model_unavailable << ',' << s.digest << ',' << s.position.value << ','
              << s.cash.value << ',' << s.fees.value << ',' << s.pending_buy.value << ','
              << s.pending_sell.value << ',' << static_cast<unsigned>(s.fault) << ',' << s.finished
              << ',' << s.censored << '\n';
            t.failed = t.failed || !o.good();
        } catch (...) {
            t.failed = true;
        }
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 2 || std::filesystem::exists(argv[1]))
            return 2;
        std::filesystem::create_directories(argv[1]);
        const std::filesystem::path dir = argv[1];
        for (unsigned variant = 0; variant < 2; ++variant) {
            const std::string name = variant ? "low_support" : "supported";
            auto c = qualification::learned_actor_config(
                qualification::learned_actor_model(variant != 0));
            std::ofstream timeline(dir / ("timeline_" + name + ".csv")),
                out(dir / ("features_" + name + ".csv"));
            timeline
                << "actor,kind,at,tick,segment,available,bid,ask,bid_size,ask_size,volume,order,"
                   "side,quantity,price,fee,quotes,submits,settlements,filled,source_inputs,events,"
                   "risk_version,cancel_requests,declined,model_unavailable,digest,position,cash,"
                   "fees,pending_buy,pending_sell,fault,finished,censored\n";
            out << "tick,available,quote_sequence,bid,ask,bid_size,ask_size,ofi_event,ofi_"
                   "cumulative,imbalance,feature_status,feature_reset,snapshot_required,"
                   "observations,publications,origin,reason,mean,variance,q10,q50,q90,support,"
                   "pooled,model_version,based_on_event,accepted_event,forecast_available,valid_"
                   "until,account_origin,account_forecast_status,risk_version,submits,position,"
                   "cash,fees,pending_buy,pending_sell\n"
                << std::setprecision(17);
            Trace trace{timeline, 1, false};
            na::Actor actor(c, Trace::observe, &trace);
            native_scenario::Generator generator({native_scenario::Family::persistent, 0, c.epoch});
            const unsigned count = variant ? 64 : native_scenario::total;
            for (unsigned n = 0; n < count; ++n) {
                const auto q = generator.next().value;
                if (actor.step(q) != Status::ok)
                    throw std::runtime_error("learned audit step");
                const auto* state = actor.forecast_state();
                if (!state)
                    throw std::runtime_error("learned audit missing state");
                const auto& f = state->features;
                const auto& p = state->publication;
                const auto& account = actor.engine().last_outcome();
                const auto& v = actor.view();
                out << n << ',' << q.available.value << ',' << f.quote.stamp.sequence << ','
                    << f.quote.bid.value << ',' << f.quote.ask.value << ','
                    << f.quote.bid_size.value << ',' << f.quote.ask_size.value << ','
                    << f.ofi_event.value << ',' << f.ofi_since_snapshot.value << ',' << f.imbalance
                    << ',' << static_cast<unsigned>(f.status) << ',' << state->feature_reset << ','
                    << state->snapshot_required << ',' << state->observations << ','
                    << state->publications << ',' << static_cast<unsigned>(p.origin) << ','
                    << static_cast<unsigned>(p.reason) << ',' << p.mean << ','
                    << p.residual_second_moment << ',' << p.q10 << ',' << p.q50 << ',' << p.q90
                    << ',' << p.support << ',' << p.pooled << ',' << p.model_version << ','
                    << p.based_on_event << ',' << actor.engine().observation_event_sequence() << ','
                    << p.available.value << ',' << p.valid_until.value << ','
                    << static_cast<unsigned>(account.forecast.origin) << ','
                    << static_cast<unsigned>(account.forecast_status) << ',' << v.risk_version
                    << ',' << v.submits << ',' << v.position.value << ',' << v.cash.value << ','
                    << v.fees.value << ',' << v.pending_buy.value << ',' << v.pending_sell.value
                    << '\n';
            }
            auto v = actor.finish();
            if (trace.failed || !out.good())
                throw std::runtime_error("learned audit output");
            timeline.close();
            out.close();
            std::ofstream(dir / ("model_" + name + ".txt")) << c.forecast.artifact();
            const auto source = encode_source_config(actor.source_config());
            if (!source)
                throw std::runtime_error("learned audit config codec");
            std::ofstream binary(dir / ("source_" + name + ".bin"), std::ios::binary);
            binary.write(reinterpret_cast<const char*>(source.value.bytes.data()),
                         static_cast<std::streamsize>(source.value.size));
            binary.close();
            std::ofstream meta(dir / ("case_" + name + ".json"));
            meta.exceptions(std::ios::failbit | std::ios::badbit);
            meta << "{\"case\":\"" << name << "\",\"model_sha256\":\""
                 << provenance::hex(provenance::sha256(c.forecast.artifact()))
                 << "\",\"quotes\":" << v.quotes << ",\"submits\":" << v.submits
                 << ",\"settlements\":" << v.settlements << ",\"source_inputs\":" << v.source_inputs
                 << ",\"events\":" << v.events << ",\"digest\":" << v.digest
                 << ",\"position\":" << v.position.value << ",\"cash\":" << v.cash.value
                 << ",\"fees\":" << v.fees.value
                 << ",\"censored\":" << (v.censored ? "true" : "false") << ",\"minimum_support\":"
                 << actor.source_config().account.published_forecast.minimum_support
                 << ",\"C02_enabled\":"
                 << (actor.source_config().account.risk_control.enabled &&
                             actor.source_config().risk_producer.enabled
                         ? "true"
                         : "false")
                 << ",\"costs_enabled\":"
                 << (actor.source_config().account.cost_runtime.enabled ? "true" : "false")
                 << ",\"native_enabled\":"
                 << (actor.source_config().account.published_forecast.native_enabled ? "true"
                                                                                     : "false")
                 << ",\"zero_reference_enabled\":"
                 << (actor.source_config().account.published_forecast.allow_zero_reference
                         ? "true"
                         : "false")
                 << "}\n";
        }
        std::ofstream(dir / "contract.txt") << na::model_contract;
        std::ofstream meta(dir / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(na::model_contract))
             << "\",\"model_is_handwritten_fixture\":true,\"fit_performed\":false,\"economic_"
                "campaign\":false,\"reserved_activation\":false,\"G2_closed\":false}\n";
        std::cout << "Learned actor canonical artifact wiring exported\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
