#include "research/build.hpp"
#include "research/native_actor.hpp"
#include <fstream>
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
        std::ofstream out(dir / "timeline.csv");
        out << "actor,kind,at,tick,segment,available,bid,ask,bid_size,ask_size,volume,order,side,"
               "quantity,price,fee,quotes,submits,settlements,filled,source_inputs,events,risk_"
               "version,cancel_requests,declined,model_unavailable,digest,position,cash,fees,"
               "pending_buy,pending_sell,fault,finished,censored\n";
        std::array<na::View, 2> results{};
        for (unsigned actor = 0; actor < 2; ++actor) {
            Trace trace{out, actor, false};
            na::Config c{};
            c.policy = actor == 0 ? na::Policy::cash : na::Policy::tracking;
            na::Actor owner(c, Trace::observe, &trace);
            native_scenario::Generator generator({native_scenario::Family::persistent, 0, c.epoch});
            for (unsigned n = 0; n < native_scenario::total; ++n)
                if (owner.step(generator.next().value) != Status::ok)
                    throw std::runtime_error("actor audit step " + std::to_string(n));
            results[actor] = owner.finish();
            if (trace.failed)
                throw std::runtime_error("actor trace output");
        }
        out.close();
        std::ofstream(dir / "contract.txt") << na::contract;
        std::ofstream meta(dir / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(na::contract))
             << "\",\"public_family\":1,\"public_ordinal\":0,\"actors\":[";
        for (unsigned actor = 0; actor < 2; ++actor) {
            if (actor)
                meta << ',';
            const auto& s = results[actor];
            meta << "{\"id\":" << actor << ",\"target_limit\":4,\"quotes\":" << s.quotes
                 << ",\"submits\":" << s.submits << ",\"settlements\":" << s.settlements
                 << ",\"position\":" << s.position.value << ",\"cash\":" << s.cash.value
                 << ",\"fees\":" << s.fees.value << ",\"source_inputs\":" << s.source_inputs
                 << ",\"events\":" << s.events << ",\"digest\":" << s.digest
                 << ",\"censored\":" << (s.censored ? "true" : "false") << "}";
        }
        meta << "],\"economic_campaign\":false,\"reserved_activation\":false,\"liquidation_"
                "implemented\":false,\"financing_implemented\":false,\"G2_closed\":false}\n";
        std::cout << "Public actor timelines exported\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
