#include "../scenarios/observed_risk_fixture.hpp"
#include <iostream>
using namespace research;
using namespace research::qualification;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        std::string g = argv[1];
        ObservedFixture f;
        if (g == "config") {
            auto c = f.config;
            c.risk_producer = {};
            bool rejected = false;
            try {
                nr::Collector x(c, {1000000205});
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            CHECK(rejected);
        } else if (g == "restart") {
            auto p = f.plan();
            CHECK(p.status == Status::ok && p.emit && p.input.kind == SourceKind::risk_restart &&
                  p.input.clock.count == 0);
            CHECK(!p.input.risk_volume_complete);
        } else if (g == "latch") {
            auto a = observed_fault_cycle(), b = observed_fault_cycle();
            CHECK(a == b && a);
        } else if (g == "native") {
            auto e = observed_native();
            CHECK(e.C02 && e.costs && e.handed_off && e.closed && e.orders == 1 && e.fills == 1 &&
                  !e.pending && !e.faults && e.version > 1024 && e.forgotten > 0 &&
                  e.cancel_requested_after_sample);
            CHECK(e.cash == 100000000000 - e.position * e.price - e.fees);
        } else {
            CHECK(f.plan().status == Status::ok);
            f.next();
            if (g == "observed") {
                auto p = f.plan();
                CHECK(p.status == Status::ok && p.input.risk_interval_volume.value == 1 &&
                      p.input.risk_volume_complete &&
                      p.input.risk_interval_begin.value == 1000000205);
            } else if (g == "zero") {
                for (std::size_t n = 0; n < f.market.count; ++n)
                    if (f.market.events[n].event_type ==
                        static_cast<std::uint8_t>(lob::domain::EventKind::ExecuteOrder))
                        f.market.events[n].event_type =
                            static_cast<std::uint8_t>(lob::domain::EventKind::CancelOrder);
                auto p = f.plan();
                CHECK(p.status == Status::ok && p.input.risk_interval_volume.value == 0 &&
                      p.input.risk_volume_complete);
            } else if (g == "depth") {
                f.quote.bid_size = {INT64_MAX};
                f.quote.ask_size = {INT64_MAX};
                auto p = f.plan();
                CHECK(p.status == Status::ok && p.input.risk_interval_volume.value == 1);
            } else if (g == "duplicate") {
                CHECK(f.plan().status == Status::ok);
                auto v = f.collector.view();
                auto p = f.plan();
                CHECK(p.status == Status::duplicate && !p.emit &&
                      v.volume == f.collector.view().volume &&
                      v.samples == f.collector.view().samples);
            } else if (g == "conflict") {
                CHECK(f.plan().status == Status::ok);
                f.market.events[0].quantity++;
                auto p = f.plan();
                CHECK(p.status == Status::conflict && p.emit && !p.input.risk_volume_complete);
            } else if (g == "gap") {
                f.next();
                CHECK(f.plan().status == Status::gap);
            } else if (g == "cadence") {
                f.market.available.value++;
                f.quote.stamp.available = f.market.available;
                CHECK(f.plan().status == Status::gap);
            } else if (g == "incomplete") {
                auto p = f.plan(false);
                CHECK(p.status == Status::unavailable && p.emit && !p.input.risk_volume_complete);
                CHECK(f.plan().status == Status::unavailable);
            } else if (g == "identity") {
                f.quote.stamp.identity.generation++;
                CHECK(f.plan().status == Status::invalid);
            } else if (g == "witness") {
                f.event = 1;
                CHECK(f.plan().status == Status::gap);
            } else if (g == "sequence") {
                f.market.events[0].kinetic_sequence++;
                CHECK(f.plan().status == Status::gap);
            } else if (g == "time") {
                f.market.events[0].exchange_timestamp = 1000000205;
                CHECK(f.plan().status == Status::future);
            } else if (g == "overflow") {
                auto& e = f.market.events[0];
                e.quantity = static_cast<std::uint64_t>(INT64_MAX) + 1;
                CHECK(f.plan().status == Status::overflow);
            } else if (g == "withdrawal") {
                risk_producer::Producer p(f.config.risk_producer, 30);
                CHECK(p.restart(f.quote, f.quote.stamp.available, 0).ingest == Status::ok);
                auto plan = f.plan(false);
                auto proposal =
                    p.sample({f.quote, plan.input.risk_interval_begin,
                              plan.input.risk_interval_volume, plan.input.risk_volume_complete},
                             f.quote.stamp.available, 0);
                CHECK(proposal.estimate.status != Status::ok && proposal.publish &&
                      proposal.update.inputs.basis.sequence == 0);
            } else if (g == "replay") {
                ObservedFixture a;
                CHECK(a.plan().status == Status::ok);
                a.next();
                auto p = f.plan(), q = a.plan();
                auto x = encode_source_input(p.input), y = encode_source_input(q.input);
                CHECK(x && y && x.value.size == y.value.size &&
                      std::equal(x.value.view().begin(), x.value.view().end(),
                                 y.value.view().begin()));
            } else
                return 2;
        }
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
