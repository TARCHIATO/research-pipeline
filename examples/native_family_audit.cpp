#include "../scenarios/family_output.hpp"
#include "../scenarios/learned_actor_fixture.hpp"
#include "research/build.hpp"
#include "research/native_family.hpp"
#include <charconv>
#include <iostream>
using namespace research;
namespace nf = native_family;
namespace output = qualification::family_output;
struct Exports {
    std::ofstream market, truth;
    bool failed{};
    static void see(void* p, const native_scenario::Quote& q, const nf::TruthPoint& t) noexcept {
        auto& e = *static_cast<Exports*>(p);
        try {
            auto b = native_scenario::encode(q);
            if (!b) {
                e.failed = true;
                return;
            }
            e.market.write(reinterpret_cast<const char*>(b.value.bytes.data()),
                           static_cast<std::streamsize>(b.value.size));
            const auto& s = t.truth;
            e.truth << q.tick << ',' << s.previous_latent << ',' << s.latent << ',' << s.bias << ','
                    << s.move_rate << ',' << s.proposed_delta << ',' << s.gap << ',' << s.reflected
                    << ',' << s.stress << ',' << t.expected_numerator << ',' << t.realized_delta
                    << '\n';
            e.failed = e.failed || !e.market.good() || !e.truth.good();
        } catch (...) {
            e.failed = true;
        }
    }
};
void witness(std::ostream& o, const nf::Witness& s) {
    o << "{\"status\":" << static_cast<unsigned>(s.status) << ",\"quotes\":" << s.quotes
      << ",\"warmup\":" << s.warmup << ",\"score\":" << s.score
      << ",\"liquidation\":" << s.liquidation << ",\"stress\":" << s.stress
      << ",\"thin\":" << s.thin << ",\"gaps\":" << s.gaps << ",\"reflections\":" << s.reflections
      << ",\"flips\":" << s.flips << ",\"zero_flow\":" << s.zero_flow
      << ",\"max_abs_step\":" << s.max_abs_step
      << ",\"squared_score_delta\":" << s.squared_score_delta
      << ",\"score_delta\":" << s.score_delta
      << ",\"score_expected_numerator\":" << s.score_expected_numerator
      << ",\"liquidation_expected_numerator\":" << s.liquidation_expected_numerator << "}\n";
}
int main(int argc, char** argv) {
    try {
        if (argc != 4 || std::filesystem::exists(argv[1]))
            return 2;
        unsigned family{}, variant{};
        const auto integer = [](const char* s, unsigned& value) {
            std::string_view t = s;
            auto end = std::from_chars(t.data(), t.data() + t.size(), value);
            return end.ec == std::errc{} && end.ptr == t.data() + t.size();
        };
        if (!integer(argv[2], family) || !integer(argv[3], variant) || family >= 8 || variant >= 6)
            return 2;
        nf::Config config{{static_cast<native_scenario::Family>(family), 0, {1000000000}},
                          static_cast<nf::Variant>(variant),
                          {}};
        if (config.variant == nf::Variant::learned4)
            config.model = qualification::learned_actor_config().forecast;
        const auto binding = nf::binding(config);
        const auto actor = nf::actor_config(config);
        const auto ec = native_evaluator::configuration(actor);
        const auto source = encode_source_config(native_actor::source_profile(actor));
        const auto finance = native_financing::encode(actor.financing);
        const auto evaluation = native_evaluator::encode(ec);
        std::filesystem::path dir = argv[1];
        std::filesystem::create_directories(dir);
        const auto binary = [&](const char* name, std::span<const std::byte> b) {
            std::ofstream f(dir / name, std::ios::binary);
            f.exceptions(std::ios::failbit | std::ios::badbit);
            f.write(reinterpret_cast<const char*>(b.data()),
                    static_cast<std::streamsize>(b.size()));
        };
        binary("source.bin", source.value.view());
        binary("financing.bin", finance.value.bytes);
        binary("evaluation.bin", evaluation.value.bytes);
        std::ofstream(dir / "binding.txt") << binding;
        std::ofstream(dir / "contract.txt") << nf::contract;
        std::ofstream timeline(dir / "timeline.csv");
        timeline << "actor,kind,at,tick,segment,available,bid,ask,bid_size,ask_size,volume,"
                    "order,side,quantity,price,fee,quotes,submits,settlements,filled,source_"
                    "inputs,events,risk_version,cancel_requests,declined,model_unavailable,"
                    "digest,position,cash,fees,pending_buy,pending_sell,fault,finished,censored,"
                    "valid_until,target,candidate,target_reason,may_increase,may_reduce,"
                    "financing,debit_interest,credit_interest,stock_borrow,cash_postings,"
                    "finance_through,posted_through,unposted_debit,unposted_credit,unposted_"
                    "borrow,finance_pending,posting_id,posting_kind,posting_amount,period_begin,"
                    "period_end,posting_available,posting_source\n";
        std::ofstream samples(dir / "points.csv");
        samples << "before,kind,at,event_sequence,account_sequence,digest,event_status,"
                   "quote_known,observation_accepted,quote_available,bid,ask,cash,position,"
                   "pending_buy,pending_sell,fees,financing,unposted_debit,unposted_credit,"
                   "unposted_borrow,increase,reduce,assessment_end,capital_breached,risk_"
                   "breached,hard_fault,status,posted_equity,unposted_expense,exit_reserve,"
                   "equity,peak,max_drawdown,max_relative_drawdown\n";

        output::Trace trace{timeline, 1, false, nullptr};
        output::Points points{samples, ec.begin, false};
        Exports exports{std::ofstream(dir / "market.bin", std::ios::binary),
                        std::ofstream(dir / "truth.csv"), false};
        exports.truth << "tick,previous_latent,latent,bias,move_rate,proposed_delta,gap,reflected,"
                         "stress,expected_numerator,realized_delta\n";
        nf::Driver driver(config, Exports::see, &exports, output::Points::see, &points,
                          output::Trace::observe, &trace);
        trace.owner = &driver.actor();
        for (unsigned n = 0; n < native_scenario::total; ++n)
            if (driver.step() != Status::ok)
                throw std::runtime_error("family actor step " + std::to_string(n));
        const auto result = driver.finish();
        if (!result.complete || trace.failed || points.failed || exports.failed)
            throw std::runtime_error("family conformance incomplete");
        std::ofstream summary(dir / "summary.json");
        summary.exceptions(std::ios::failbit | std::ios::badbit);
        output::report(summary, result.evaluation);
        std::ofstream w(dir / "witness.json");
        w.exceptions(std::ios::failbit | std::ios::badbit);
        witness(w, result.witness);
        std::ofstream meta(dir / "case.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"family\":" << family << ",\"variant\":" << variant
             << ",\"ordinal\":0,\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(nf::contract)) << "\",\"quote_digest\":\""
             << provenance::hex(result.quotes) << "\",\"truth_digest\":\""
             << provenance::hex(result.truth) << "\",\"final_state\":\""
             << provenance::hex(result.final_state)
             << "\",\"complete\":true,\"fit\":false,\"selection\":false,\"economic_campaign\":"
                "false,\"G2_closed\":false}\n";
        std::cout << "public family " << family << " variant " << variant << " complete\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
