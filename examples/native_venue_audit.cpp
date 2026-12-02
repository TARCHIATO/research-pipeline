#include "../scenarios/venue_fixture.hpp"
#include "research/build.hpp"
#include <fstream>
#include <iostream>
using namespace research;
using namespace research::qualification;
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::filesystem::path dir = argv[1];
        if (!std::filesystem::create_directory(dir))
            throw std::runtime_error("new public venue directory required");
        std::ofstream configs(dir / "cases.csv"), ops(dir / "operations.csv"),
            out(dir / "settlements.csv");
        for (auto* f : {&configs, &ops, &out})
            f->exceptions(std::ios::failbit | std::ios::badbit);
        configs << "case,latency,top_ppm,flow_ppm,bucket_lots,fee_per_asset,max_child\n";
        ops << "case,sequence,kind,at,tick,bid,ask,bid_size,ask_size,volume,order,attempt,side,"
               "quantity,sent,valid_until,limit,max_fee,buy_stock,sell_stock,credit,admitted,"
               "completed,pending\n";
        out << "case,ordinal,order,handoff,arrival,quote_tick,quote_available,side,requested,"
               "filled,price,fees,reason,stock_before,stock_after,credit_before,credit_after,"
               "closure_source\n";
        unsigned settlements{};
        for (unsigned id = 1; id <= 12; ++id) {
            nv::Config c{};
            if (id == 3) {
                c.flow_ppm = 33333;
                c.latency = {1};
            }
            if (id == 4) {
                c.flow_ppm = 0;
                c.latency = {1};
            }
            if (id == 5 || id == 6 || id == 7 || id == 10)
                c.latency = {1};
            if (id == 9)
                c.latency = {ns::cadence - 1};
            if (id == 12)
                c.top_ppm = 1000;
            VenueFixture f(c, 0);
            std::uint64_t sequence{};
            configs << id << ',' << c.latency.value << ',' << c.top_ppm << ',' << c.flow_ppm << ','
                    << c.bucket_lots << ',' << c.fee_per_asset.value << ',' << c.maximum_child.value
                    << '\n';
            auto row = [&](unsigned kind, Time at, const DispatchCommand* command) {
                const auto v = f.venue->view();
                const auto& q = f.quote;
                ops << id << ',' << ++sequence << ',' << kind << ',' << at.value << ','
                    << (kind == 1 ? q.tick : 0) << ',' << (kind == 1 ? q.bid : 0) << ','
                    << (kind == 1 ? q.ask : 0) << ',' << (kind == 1 ? q.bid_size : 0) << ','
                    << (kind == 1 ? q.ask_size : 0) << ','
                    << (kind == 1 ? q.executed_bid + q.executed_ask : 0) << ','
                    << (command ? command->order.id : 0) << ',' << (command ? command->attempt : 0)
                    << ',' << (command ? static_cast<unsigned>(command->order.side) : 0) << ','
                    << (command ? command->order.quantity.value : 0) << ','
                    << (command ? command->order.sent.value : 0) << ','
                    << (command ? command->valid_until.value : 0) << ','
                    << (command ? command->limit.value : 0) << ','
                    << (command ? command->maximum_fee_per_asset.value : 0) << ',' << v.buy_stock
                    << ',' << v.sell_stock << ',' << v.credit_micro << ',' << v.admitted << ','
                    << v.completed << ',' << v.pending << '\n';
            };
            auto market = [&](std::int64_t bid = 9999, std::int64_t ask = 10001,
                              std::uint64_t buys = 1000, std::uint64_t sells = 100,
                              std::uint64_t volume = 10) {
                f.step(bid, ask, buys, sells, volume);
                row(1, f.quote.available, nullptr);
            };
            const unsigned preload = id == 3 ? 4 : id == 10 ? 1 : 10;
            for (unsigned n = 0; n < preload; ++n)
                market();
            if (id == 5)
                market(9996, 10004, 16, 4, 0);
            if (id == 10)
                market(9999, 10001, 1000, 100, 0);
            auto receive = [&](DispatchCommand command, Time handoff) {
                if (f.venue->receive(command, handoff) != Status::ok)
                    throw std::runtime_error("audit admission");
                row(2, handoff, &command);
            };
            auto command = f.command(1, id == 2 ? Side::sell : Side::buy);
            if (id == 6)
                command.limit = {100000000};
            if (id == 7)
                command.maximum_fee_per_asset = {999};
            if (id == 8) {
                for (auto order : {40ULL, 1ULL, 9ULL}) {
                    auto cmd = f.command(order, order == 1 ? Side::sell : Side::buy);
                    receive(cmd, cmd.order.sent);
                }
            } else if (id == 11) {
                market();
                receive(command, {f.quote.available.value + 1});
            } else
                receive(command, command.order.sent);
            while (f.venue->next_due()) {
                const auto due = f.venue->next_due().value;
                while (f.quote.available.value + ns::cadence <= due.value)
                    market(id == 1 || id == 9 ? 10000
                           : id == 2          ? 9998
                                              : 9999,
                           id == 1 || id == 9 ? 10002
                           : id == 2          ? 10000
                                              : 10001);
                auto s = f.venue->settle(due);
                if (!s)
                    throw std::runtime_error("audit arrival");
                row(3, due, nullptr);
                const auto& v = s.value;
                out << id << ',' << v.ordinal << ',' << v.order << ',' << v.handoff.value << ','
                    << v.arrival.value << ',' << v.quote_tick << ',' << v.quote_available.value
                    << ',' << static_cast<unsigned>(v.side) << ',' << v.requested.value << ','
                    << v.filled.value << ',' << v.quote_price.value << ',' << v.fill.fees.value
                    << ',' << static_cast<unsigned>(v.reason) << ',' << v.stock_before << ','
                    << v.stock_after << ',' << v.credit_before << ',' << v.credit_after << ','
                    << v.closure.source_id << '\n';
                ++settlements;
            }
        }
        const auto e = native_venue_roundtrip();
        std::ofstream native(dir / "native-account.json");
        native.exceptions(std::ios::failbit | std::ios::badbit);
        native << "{\"orders\":" << e.orders << ",\"settled\":" << e.settled
               << ",\"fills\":" << e.fills << ",\"pending\":" << e.pending
               << ",\"events\":" << e.events << ",\"position\":" << e.position
               << ",\"cash\":" << e.cash << ",\"fees\":" << e.fees
               << ",\"filled_quantity\":" << e.filled_quantity
               << ",\"arrival_price\":" << e.arrival_price
               << ",\"handed_off\":" << (e.handed_off ? "true" : "false")
               << ",\"closed\":" << (e.closed ? "true" : "false")
               << ",\"deadline_before_arrival\":" << (e.deadline_before_arrival ? "true" : "false")
               << ",\"profile\":\"public_wiring_C02_and_dynamic_cost_disabled\"}\n";
        std::ofstream spec(dir / "venue-contract.txt");
        spec.exceptions(std::ios::failbit | std::ios::badbit);
        spec << nv::contract;
        std::ofstream meta(dir / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(nv::contract))
             << "\",\"role\":\"public_execution_conformance\",\"cases\":12,\"settlements\":"
             << settlements << ",\"reserved_trials\":0,\"G2_closed\":false}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
