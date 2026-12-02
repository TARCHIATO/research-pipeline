#include "../scenarios/cost_update_fixture.hpp"
#include <iomanip>
#include <iostream>
using namespace research;
using namespace research::qualification;
void header() {
    std::cout << "event,kind,time,status,version,observed,provenance,decision,cost_"
                 "status,suggested,generated_cancels,cancel_id,unresolved,cash,"
                 "position,fees,financing,pending_buy,pending_sell,parent_phase,parent_"
                 "quantity,executed,live,escrow,remaining,available,parent_cost_status,"
                 "horizon,terminal,projected,entry,adjustment,exit,borrow,digest\n";
}
void row(const Event& e, const EventOutcome& o, const Observation&, const SessionEngine&) {
    const auto& p = o.parent;
    const auto& c = o.parent_cost;
    std::cout << e.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
              << ',' << static_cast<unsigned>(o.status) << ',' << o.cost_version << ','
              << o.cost_observed_through.value << ',' << static_cast<unsigned>(o.cost_provenance[0])
              << ',' << o.decision.id << ',' << static_cast<unsigned>(o.cost_status) << ','
              << o.suggested_delta.value << ',' << o.generated_cancels << ',' << o.cancel_id << ','
              << o.unresolved_cancels << ',' << o.account.cash.value << ','
              << o.account.position.value << ',' << o.account.fees.value << ','
              << o.account.financing.value << ',' << o.account.pending_buy.value << ','
              << o.account.pending_sell.value << ',' << static_cast<unsigned>(p.phase) << ','
              << p.mandate.quantity.value << ',' << p.executed.value << ',' << p.live.value << ','
              << p.escrow.value << ',' << p.remaining.value << ',' << p.available.value << ','
              << static_cast<unsigned>(c.status) << ',' << c.horizon.value << ','
              << c.terminal.value << ',' << c.projected.total << ',' << c.projected.entry << ','
              << c.projected.readjustment << ',' << c.projected.exit << ',' << c.projected.borrow
              << ',' << o.digest << '\n';
}
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            throw std::runtime_error("directional|parent NEW_JOURNAL | replay JOURNAL");
        std::cout << std::setprecision(17);
        header();
        if (std::string_view(argv[1]) == "replay") {
            auto j = DurableSession::open(argv[2]);
            auto core = std::make_unique<SessionEngine>(j->engine().config());
            std::uint64_t cursor{};
            Observation q{};
            for (;;) {
                auto e = j->read_event(cursor);
                if (e.status == Status::unavailable)
                    break;
                if (!e)
                    throw std::runtime_error("read");
                if (e.value.kind == EventKind::observation)
                    q = e.value.observation;
                auto out = core->apply(e.value);
                if (!out.consumed)
                    throw std::runtime_error("consume");
                row(e.value, out, q, *core);
            }
            if (core->digest() != j->engine().digest())
                throw std::runtime_error("digest");
        } else {
            const std::string_view mode = argv[1];
            if (mode != "parent" && mode != "directional")
                throw std::runtime_error("mode");
            CostUpdateDriver d(updating_cost_config(mode == "parent"), argv[2]);
            cost_update_cycle(d, row);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
