#include "../scenarios/observed_risk_fixture.hpp"
#include "research/build.hpp"
#include <fstream>
#include <iostream>
using namespace research;
int main(int argc, char** argv) {
    try {
        if (argc != 2 || std::filesystem::exists(argv[1]))
            return 2;
        std::filesystem::create_directories(argv[1]);
        std::filesystem::path dir = argv[1];
        std::ofstream trace(dir / "samples.csv");
        std::ofstream market(dir / "market.csv");
        trace.exceptions(std::ios::failbit | std::ios::badbit);
        market.exceptions(std::ios::failbit | std::ios::badbit);
        auto e = qualification::observed_native(&trace, &market);
        market.close();
        trace.close();
        std::ofstream(dir / "contract.txt") << native_risk::contract;
        std::ofstream out(dir / "metadata.json");
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << "{\n\"source_hash\":\"" << source_hash << "\",\n\"contract_sha256\":\""
            << provenance::hex(provenance::sha256(native_risk::contract)) << "\",\n";
#define FIELD(name) out << "\"" #name "\":" << e.name << ",\n"
        FIELD(quotes);
        FIELD(samples);
        FIELD(observed_volume);
        FIELD(version);
        FIELD(retained);
        FIELD(forgotten);
        FIELD(events);
        FIELD(orders);
        FIELD(fills);
        FIELD(pending);
        FIELD(withdrawals);
        FIELD(faults);
        FIELD(position);
        FIELD(cash);
        FIELD(fees);
        FIELD(price);
        FIELD(filled);
        FIELD(C02);
        FIELD(costs);
        FIELD(handed_off);
        FIELD(closed);
        FIELD(cancel_requested_after_sample);
#undef FIELD
        out << "\"economic_campaign\":false,\"reserved_activation\":false,\"G2_closed\":false}\n";
        std::cout << "Observed C02 public wiring exported\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
