#include "../scenarios/financing_fixture.hpp"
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
              << ',' << s.financing.value << ',' << s.debit_interest.value << ','
              << s.credit_interest.value << ',' << s.stock_borrow.value << ',' << s.cash_postings
              << ',' << s.funding.through.value << ',' << s.funding.posted_through.value << ','
              << s.funding.unposted[0].value << ',' << s.funding.unposted[1].value << ','
              << s.funding.unposted[2].value << ',' << s.funding.pending << ',' << r.cash.id << ','
              << static_cast<unsigned>(r.cash.kind) << ',' << r.cash.amount.value << ','
              << r.cash.period_begin.value << ',' << r.cash.period_end.value << ','
              << r.cash.available.value << ',' << r.cash.source_id << '\n';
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
            const std::string name = k ? "short" : "credit";
            auto kind = k ? qualification::ExitCase::short_position
                          : qualification::ExitCase::long_position;
            auto config = qualification::financed_actor_config(kind);
            if (!k)
                config.policy = na::Policy::cash;
            const auto funding = native_financing::encode(config.financing);
            if (!funding)
                throw std::runtime_error("financing config codec");
            std::ofstream funding_file(dir / ("financing_" + name + ".bin"), std::ios::binary);
            funding_file.write(reinterpret_cast<const char*>(funding.value.bytes.data()), 33);
            funding_file.close();
            std::ofstream out(dir / ("timeline_" + name + ".csv"));
            out << "actor,kind,at,tick,segment,available,bid,ask,bid_size,ask_size,volume,order,"
                   "side,quantity,price,fee,quotes,submits,settlements,filled,source_inputs,events,"
                   "risk_version,cancel_requests,declined,model_unavailable,digest,position,cash,"
                   "fees,pending_buy,pending_sell,fault,finished,censored,valid_until,target,"
                   "candidate,target_reason,may_increase,may_reduce,financing,debit_interest,"
                   "credit_interest,stock_borrow,cash_postings,finance_through,posted_through,"
                   "unposted_debit,unposted_credit,unposted_borrow,finance_pending,posting_id,"
                   "posting_kind,posting_amount,period_begin,period_end,posting_available,posting_"
                   "source\n";
            const auto cold_source = encode_source_config(na::source_profile(config));
            if (!cold_source)
                throw std::runtime_error("funding source binding");
            const auto source_digest =
                provenance::sha256({reinterpret_cast<const char*>(cold_source.value.bytes.data()),
                                    cold_source.value.size});
            const auto funding_digest =
                provenance::sha256({reinterpret_cast<const char*>(funding.value.bytes.data()), 33});
            const auto funding_begin =
                config.epoch.value +
                static_cast<std::uint64_t>(native_scenario::warmup) * native_scenario::cadence +
                205;
            const auto funding_end =
                config.epoch.value +
                static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence + 205;
            std::ofstream binding(dir / ("binding_" + name + ".txt"));
            binding.exceptions(std::ios::failbit | std::ios::badbit);
            binding << "RPACTORBINDING056\npolicy " << static_cast<unsigned>(config.policy)
                    << "\nepoch " << config.epoch.value << "\nlimit " << config.limit.value
                    << "\nliquidate " << config.liquidate << "\nsource "
                    << provenance::hex(source_digest) << "\nfinancing "
                    << provenance::hex(funding_digest) << "\nbegin " << funding_begin << "\nend "
                    << funding_end << '\n';
            binding.close();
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
                 << ",\"financing\":" << v.financing.value
                 << ",\"debit_interest\":" << v.debit_interest.value
                 << ",\"credit_interest\":" << v.credit_interest.value
                 << ",\"stock_borrow\":" << v.stock_borrow.value
                 << ",\"cash_postings\":" << v.cash_postings
                 << ",\"finance_through\":" << v.funding.through.value
                 << ",\"posted_through\":" << v.funding.posted_through.value
                 << ",\"funding_begin\":" << funding_begin << ",\"funding_end\":" << funding_end
                 << ",\"policy\":" << static_cast<unsigned>(config.policy)
                 << ",\"censored\":" << (v.censored ? "true" : "false") << "}\n";
        }
        std::ofstream(dir / "contract.txt") << native_financing::contract;
        std::ofstream meta(dir / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(native_financing::contract))
             << "\",\"public_declared_financing_fixture\":true,\"economic_campaign\":false,"
                "\"reserved_"
                "activation\":false,\"financing_implemented\":true,\"G2_closed\":false}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
