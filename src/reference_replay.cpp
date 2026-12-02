#include "research/build.hpp"
#include "research/reference.hpp"
#include <fstream>
#include <iomanip>
#include <locale>
#include <stdexcept>
namespace research::reference {
namespace {
void trace_header(std::ostream& s) {
    s << "case,seed,policy,index,available,bid,ask,bid_size,ask_size,mean,second_moment,q10,q50,"
         "q90,origin,target,suggested,position,pending_buy,pending_sell,cash,fees,closing_fee,"
         "equity,drawdown,inventory_ns,submits,fills,cancel_replies,events,digest\n";
}
void trace_line(std::ostream& s, std::string_view name, std::uint64_t seed, economic::Policy p,
                const economic::Row& r) {
    const auto& q = r.quote;
    const auto& f = r.forecast;
    const auto& a = r.account;
    s << name << ',' << seed << ',' << (p == economic::Policy::learned ? "learned" : "zero") << ','
      << r.index << ',' << q.stamp.available.value << ',' << q.bid.value << ',' << q.ask.value
      << ',' << q.bid_size.value << ',' << q.ask_size.value << ',' << f.mean << ','
      << f.residual_second_moment << ',' << f.q10 << ',' << f.q50 << ',' << f.q90 << ','
      << static_cast<unsigned>(f.origin) << ',' << r.target.value << ',' << r.suggested.value << ','
      << a.position.value << ',' << a.pending_buy.value << ',' << a.pending_sell.value << ','
      << a.cash.value << ',' << a.fees.value << ',' << r.closing_fee_reserve.value << ','
      << r.equity.value << ',' << r.drawdown.value << ',' << r.absolute_inventory_ns << ','
      << r.submits << ',' << r.fills << ',' << r.cancel_replies << ',' << r.events << ','
      << r.digest << '\n';
}
void summary_header(std::ostream& s) {
    s << "case,seed,policy,observations,events,submits,fills,turnover,cancel_replies,inventory_ns,"
         "rejected_intents,cash,fees,equity,pnl,max_drawdown,closing_fee,gross_mid_pnl,spread_cost,"
         "position,pending_buy,pending_sell,digest\n";
}
void summary_line(std::ostream& s, std::string_view name, std::uint64_t seed, economic::Policy p,
                  const economic::Summary& a) {
    s << name << ',' << seed << ',' << (p == economic::Policy::learned ? "learned" : "zero") << ','
      << a.observations << ',' << a.events << ',' << a.submits << ',' << a.fills << ','
      << a.turnover << ',' << a.cancel_replies << ',' << a.absolute_inventory_ns << ','
      << a.rejected_intents << ',' << a.cash.value << ',' << a.fees.value << ',' << a.equity.value
      << ',' << a.pnl.value << ',' << a.max_drawdown.value << ',' << a.closing_fee_reserve.value
      << ',' << a.gross_mid_pnl.value << ',' << a.spread_cost.value << ',' << a.position.value
      << ',' << a.pending_buy.value << ',' << a.pending_sell.value << ',' << a.digest << '\n';
}
} // namespace
void replay(const Frozen& ref, ReplaySet set, const std::filesystem::path& out) {
    if (set > ReplaySet::consumed_test)
        throw std::invalid_argument("reference replay set");
    if (!std::filesystem::create_directory(out))
        throw std::runtime_error("new replay output required");
    std::filesystem::permissions(out, std::filesystem::perms::owner_all);
    std::ofstream trace(out / "trace.csv"), summary(out / "summary.csv"),
        result(out / "replay.json");
    for (auto* s : {&trace, &summary, &result}) {
        s->exceptions(std::ios::badbit | std::ios::failbit);
        s->imbue(std::locale::classic());
        *s << std::setprecision(17);
    }
    trace_header(trace);
    summary_header(summary);
    std::uint64_t observations{}, sessions{};
    for (auto role : {Role::null_control, Role::signal}) {
        auto family =
            role == Role::signal ? study::Family::persistent_signal : study::Family::null_price;
        auto name =
            std::string(role == Role::signal ? "signal" : "null") + "_h1000000_l200000_fee10";
        const auto count = set == ReplaySet::consumed_test ? 8U : 2U;
        for (std::size_t i = 0; i < count; ++i) {
            auto seed = set == ReplaySet::consumed_test ? ref.consumed_seeds()[i]
                                                        : study::validation_seeds[i];
            auto slot = set == ReplaySet::consumed_test ? 0 : i;
            auto t =
                economic::trajectory(family, seed,
                                     set == ReplaySet::consumed_test ? study::Cohort::heldout
                                                                     : study::Cohort::validation,
                                     slot, ref.manifest().points, {1000000}, {200000});
            for (auto policy : {economic::Policy::learned, economic::Policy::zero_reference}) {
                auto runner = ref.make_runner(role, policy);
                economic::Row last{};
                for (auto q : t.quotes) {
                    last = runner->step(q);
                    trace_line(trace, name, seed, policy, last);
                    ++observations;
                }
                summary_line(summary, name, seed, policy, runner->summary(last));
                ++sessions;
            }
        }
    }
    result << "{\"bundle_sha256\":\"" << ref.commitment() << "\",\"producer_source\":\""
           << ref.manifest().producer_source << "\",\"consumer_source\":\"" << source_hash
           << "\",\"consumer_build\":\"" << build_contract_hash << "\",\"cohort\":\""
           << (set == ReplaySet::consumed_test ? "consumed_test" : "public_validation")
           << "\",\"sessions\":" << sessions << ",\"trace_rows\":" << observations
           << ",\"new_statistical_confirmation\":false,\"market_qualification\":false}\n";
}
} // namespace research::reference
