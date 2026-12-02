#pragma once
#include "research/native_family.hpp"
#include <fstream>
#include <iomanip>
namespace research::qualification::family_output {
using namespace research;
namespace na = native_actor;
struct Trace {
    std::ostream& stream;
    unsigned actor{};
    bool failed{};
    const na::Actor* owner{};
    static void observe(void* p, const na::Record& r) noexcept {
        if ((r.kind == na::Kind::market || r.kind == na::Kind::risk) &&
            r.quote.tick != native_scenario::warmup - 1)
            return;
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
struct Points {
    std::ostream& out;
    Time begin{};
    bool failed{};
    static void see(void* ptr, const native_evaluator::Sample& s,
                    const native_evaluator::Point& p) noexcept {
        auto& t = *static_cast<Points*>(ptr);
        if (s.at.value < t.begin.value)
            return;
        try {
            t.out << s.before << ',' << static_cast<unsigned>(s.kind) << ',' << s.at.value << ','
                  << s.event_sequence << ',' << s.account_sequence << ',' << s.digest << ','
                  << static_cast<unsigned>(s.event_status) << ',' << s.quote_known << ','
                  << s.observation_accepted << ',' << s.quote.stamp.available.value << ','
                  << s.quote.bid.value << ',' << s.quote.ask.value << ',' << s.account.cash.value
                  << ',' << s.account.position.value << ',' << s.account.pending_buy.value << ','
                  << s.account.pending_sell.value << ',' << s.account.fees.value << ','
                  << s.account.financing.value << ',' << s.funding.unposted[0].value << ','
                  << s.funding.unposted[1].value << ',' << s.funding.unposted[2].value << ','
                  << s.increase << ',' << s.reduce << ',' << s.assessment_end.value << ','
                  << s.capital_breached << ',' << s.risk_breached << ',' << s.hard_fault << ','
                  << static_cast<unsigned>(p.status) << ',' << p.posted_equity.value << ','
                  << p.unposted_expense.value << ',' << p.exit_reserve.value << ','
                  << p.equity.value << ',' << p.peak.value << ',' << p.max_drawdown.value << ','
                  << std::setprecision(17) << p.max_relative_drawdown << '\n';
            t.failed = t.failed || !t.out.good();
        } catch (...) {
            t.failed = true;
        }
    }
};
inline void report(std::ostream& o, const native_evaluator::Summary& s) {
    o << std::setprecision(17) << "{\"status\":" << static_cast<unsigned>(s.status)
      << ",\"finished\":" << s.finished << ",\"censored\":" << s.censored
      << ",\"hard_fault\":" << s.hard_fault << ",\"return_defined\":" << s.return_defined
      << ",\"initial_defined\":" << s.initial_defined << ",\"final_defined\":" << s.final_defined
      << ",\"exposure_defined\":" << s.exposure_defined << ",\"events\":" << s.events
      << ",\"samples\":" << s.samples << ",\"quotes\":" << s.quotes
      << ",\"rejected_events\":" << s.rejected_events
      << ",\"observed_end\":" << s.observed_end.value;
    const auto duration = [&](const char* n, Duration d) { o << ",\"" << n << "\":" << d.value; };
    duration("observed", s.observed);
    duration("score_observed", s.score_observed);
    duration("score_fresh", s.score_fresh);
    duration("fresh", s.fresh);
    duration("assessed", s.assessed);
    duration("increase", s.increase);
    duration("reduce", s.reduce);
    duration("capital_breach", s.capital_breach);
    duration("risk_breach", s.risk_breach);
    const auto area = [&](const char* n, native_evaluator::Area a) {
        o << ",\"" << n << "_lo\":" << a.lo << ",\"" << n << "_hi\":" << a.hi;
    };
    area("asset_time", s.asset_time);
    area("committed_time", s.committed_time);
    area("notional_time", s.notional_time);
    area("score_asset_time", s.score_asset_time);
    area("score_committed_time", s.score_committed_time);
    area("score_notional_time", s.score_notional_time);
    const auto money = [&](const char* n, Money v) { o << ",\"" << n << "\":" << v.value; };
    money("initial_equity", s.initial_equity);
    money("final_equity", s.final_equity);
    money("pnl", s.pnl);
    money("peak", s.peak);
    money("max_drawdown", s.max_drawdown);
    money("exit_reserve", s.exit_reserve);
    money("unposted_expense", s.unposted_expense);
    money("cash", s.cash);
    money("fees", s.fees);
    money("financing", s.financing);
    o << ",\"position\":" << s.position.value << ",\"pending_buy\":" << s.pending_buy.value
      << ",\"pending_sell\":" << s.pending_sell.value
      << ",\"max_relative_drawdown\":" << s.max_relative_drawdown
      << ",\"simple_return\":" << s.simple_return
      << ",\"average_score_inventory\":" << s.average_score_inventory << "}\n";
}

} // namespace research::qualification::family_output
