#include "../scenarios/closeout_fixture.hpp"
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
    const na::Actor* owner{};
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
              << ',' << s.censored << ',' << r.valid_until.value << ','
              << (t.owner ? t.owner->engine().last_outcome().decision.target.value : 0) << ','
              << (t.owner ? t.owner->engine().last_outcome().target_policy.candidate.value : 0)
              << ','
              << (t.owner
                      ? static_cast<unsigned>(t.owner->engine().last_outcome().target_policy.reason)
                      : 0)
              << ',' << (t.owner ? t.owner->engine().last_outcome().permission.may_increase : false)
              << ',' << (t.owner ? t.owner->engine().last_outcome().permission.may_reduce : false)
              << '\n';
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
        std::filesystem::path dir = argv[1];
        for (unsigned k = 0; k < 2; ++k) {
            const std::string name = k ? "blocked" : "long";
            auto kind =
                k ? qualification::ExitCase::blocked_bid : qualification::ExitCase::long_position;
            auto config = qualification::closeout_config(kind);
            std::ofstream out(dir / ("timeline_" + name + ".csv"));
            out << "actor,kind,at,tick,segment,available,bid,ask,bid_size,ask_size,volume,order,"
                   "side,quantity,price,fee,quotes,submits,settlements,filled,source_inputs,events,"
                   "risk_version,cancel_requests,declined,model_unavailable,digest,position,cash,"
                   "fees,pending_buy,pending_sell,fault,finished,censored,valid_until,target,"
                   "candidate,target_reason,may_increase,may_reduce\n";
            Trace trace{out, 1, false, nullptr};
            na::Actor actor(config, Trace::observe, &trace);
            trace.owner = &actor;
            qualification::CloseoutQuotes quotes(kind);
            for (unsigned n = 0; n < native_scenario::total; ++n)
                if (actor.step(quotes.next()) != Status::ok)
                    throw std::runtime_error("closeout audit step " + std::to_string(n));
            auto v = actor.finish();
            if (trace.failed)
                throw std::runtime_error("closeout audit IO");
            out.close();
            auto wire = encode_source_config(actor.source_config());
            if (!wire)
                throw std::runtime_error("closeout source codec");
            std::ofstream cfg(dir / ("source_" + name + ".bin"), std::ios::binary);
            cfg.write(reinterpret_cast<const char*>(wire.value.bytes.data()),
                      static_cast<std::streamsize>(wire.value.size));
            const auto& s = actor.source_config().account.closeout;
            std::ofstream meta(dir / ("case_" + name + ".json"));
            meta.exceptions(std::ios::failbit | std::ios::badbit);
            meta << "{\"case\":\"" << name << "\",\"quotes\":" << v.quotes
                 << ",\"submits\":" << v.submits << ",\"settlements\":" << v.settlements
                 << ",\"source_inputs\":" << v.source_inputs << ",\"events\":" << v.events
                 << ",\"digest\":" << v.digest << ",\"position\":" << v.position.value
                 << ",\"cash\":" << v.cash.value << ",\"fees\":" << v.fees.value
                 << ",\"entry_position\":" << v.closeout_entry.value
                 << ",\"liquidation_submits\":" << v.liquidation_submits
                 << ",\"liquidation_settlements\":" << v.liquidation_settlements
                 << ",\"begin\":" << s.begin.value << ",\"deadline\":" << s.deadline.value
                 << ",\"censored\":" << (v.censored ? "true" : "false") << "}\n";
        }
        std::ofstream(dir / "contract.txt") << closeout_contract;
        std::ofstream meta(dir / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(closeout_contract))
             << "\",\"handwritten_depth_fixture\":true,\"economic_campaign\":false,\"reserved_"
                "activation\":false,\"financing_implemented\":false,\"G2_closed\":false}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
