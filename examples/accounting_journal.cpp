#include "../scenarios/accounting_scenario.hpp"
#include "research/build.hpp"
#include "research/journal.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 4)
            throw std::invalid_argument(
                "Usage: accounting_journal full|prefix|resume|inspect JOURNAL [TRACE.csv]");
        const std::string action = argv[1];
        if (action != "full" && action != "prefix" && action != "resume" && action != "inspect")
            throw std::invalid_argument("Unknown action");
        auto session = (action == "full" || action == "prefix")
                           ? research::DurableSession::create(
                                 argv[2], research::qualification::accounting_config())
                           : research::DurableSession::open(argv[2]);
        std::ofstream trace;
        if (argc == 4) {
            if (std::filesystem::exists(argv[3]))
                throw std::invalid_argument("Trace output already exists");
            trace.exceptions(std::ios::failbit | std::ios::badbit);
            trace.open(argv[3]);
            trace << "sequence,kind,status,action_status,cash_micro,position,pending_buy,pending_"
                     "sell,fees_micro,financing_micro,correction_count,cash_posting_count,pending_"
                     "buy_cash,pending_sell_cash,pending_buy_fees,pending_sell_fees,fill_count,"
                     "decision_id,target,suggested_delta,capital_reason,cash_gap,short_gap,initial_"
                     "gap,maintenance_gap,reconciliation_required,unresolved_cancels,unconfirmed_"
                     "orders,permission,digest\n";
        }
        if (action != "inspect") {
            const auto events = research::qualification::accounting_events();
            const auto end = action == "prefix" ? std::size_t{7} : events.size();
            if (session->engine().sequence() > end)
                throw std::invalid_argument(
                    "Journal is not a prefix of this qualification scenario");
            for (std::size_t n = static_cast<std::size_t>(session->engine().sequence()); n < end;
                 ++n) {
                const auto result = session->append(events[n]);
                if (!result.committed || !result.outcome.consumed)
                    throw std::runtime_error("Event not committed");
                const auto& o = result.outcome;
                if (o.status != research::Status::ok && o.status != research::Status::duplicate)
                    throw std::runtime_error("Financial event rejected at sequence " +
                                             std::to_string(o.sequence));
                if (trace.is_open())
                    trace << o.sequence << ',' << static_cast<unsigned>(events[n].kind) << ','
                          << static_cast<unsigned>(o.status) << ','
                          << static_cast<unsigned>(o.action_status) << ',' << o.account.cash.value
                          << ',' << o.account.position.value << ',' << o.account.pending_buy.value
                          << ',' << o.account.pending_sell.value << ',' << o.account.fees.value
                          << ',' << o.account.financing.value << ',' << o.account.correction_count
                          << ',' << o.account.cash_posting_count << ','
                          << o.account.pending_buy_cash.value << ','
                          << o.account.pending_sell_cash.value << ','
                          << o.account.pending_buy_fees.value << ','
                          << o.account.pending_sell_fees.value << ',' << o.account.fill_count << ','
                          << o.decision.id << ',' << o.decision.target.value << ','
                          << o.suggested_delta.value << ','
                          << static_cast<unsigned>(o.capital.reason) << ','
                          << o.capital.cash_gap.value << ',' << o.capital.short_gap.value << ','
                          << o.capital.initial_gap.value << ',' << o.capital.maintenance_gap.value
                          << ',' << (o.reconciliation_required ? 1 : 0) << ','
                          << o.unresolved_cancels << ',' << o.unconfirmed_orders << ','
                          << static_cast<unsigned>(o.permission.state) << ',' << o.digest << '\n';
            }
        }
        if (trace.is_open())
            trace.close();
        const auto& e = session->engine();
        const auto& a = e.account();
        std::cout << "{\"schema\":" << research::event_schema_version << ",\"source_hash\":\""
                  << research::source_hash << "\",\"build_contract_hash\":\""
                  << research::build_contract_hash << "\",\"sequence\":" << e.sequence()
                  << ",\"digest\":" << e.digest() << ",\"cash_micro\":" << a.cash.value
                  << ",\"position\":" << a.position.value
                  << ",\"pending_buy\":" << a.pending_buy.value
                  << ",\"pending_sell\":" << a.pending_sell.value
                  << ",\"fees_micro\":" << a.fees.value << ",\"fill_count\":" << a.fill_count
                  << ",\"financing_micro\":" << a.financing.value
                  << ",\"correction_count\":" << a.correction_count
                  << ",\"cash_posting_count\":" << a.cash_posting_count
                  << ",\"borrow_revision\":" << e.borrow_revision()
                  << ",\"unresolved_cancels\":" << e.last_outcome().unresolved_cancels
                  << ",\"unconfirmed_orders\":" << e.last_outcome().unconfirmed_orders
                  << ",\"permission\":" << static_cast<unsigned>(e.last_outcome().permission.state)
                  << ",\"permission_reason\":"
                  << static_cast<unsigned>(e.last_outcome().permission.reason) << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
