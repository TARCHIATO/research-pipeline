#include "../scenarios/design_fixture.hpp"
#include "research/build.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
using namespace research;
namespace nd = native_design;
namespace fx = qualification::design;
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit);
    return {std::istreambuf_iterator<char>(f), {}};
}
void stats(std::ostream& o, const nd::Statistics& s) {
    o << std::setprecision(17) << s.metrics_defined << ',' << s.cash_adjusted << ','
      << s.sharpe_defined << ',' << s.constraints_ok << ',' << s.coverage_ok << ',' << s.rows << ','
      << s.censored << ',' << s.faults << ',' << s.breaches << ',' << s.uncovered << ',' << s.mean
      << ',' << s.sd << ',' << s.sharpe << ',' << s.mean_mdd << ',' << s.mdd95 << ',' << s.worst_mdd
      << ',' << s.mean_exposure;
}
int main(int argc, char** argv) {
    try {
        if (argc != 5 || std::filesystem::exists(argv[2]))
            return 2;
        const std::string command = argv[1];
        if (command != "qualify" && command != "freeze")
            return 2;
        const std::filesystem::path out = argv[2];
        const auto inventory = read(argv[3]);
        const auto proof = nd::verify_reference059(argv[4]);
        std::filesystem::create_directory(out);
        std::ofstream(out / "conformance-059.sha256") << nd::reference_inventory();
        std::ofstream(out / "contract.txt") << nd::contract;
        const auto frozen = command == "freeze"
                                ? nd::freeze_reserved(out / "frozen-design", inventory, proof)
                                : nd::freeze_fixture(out / "frozen-design", inventory, proof);
        if (nd::load(out / "frozen-design", frozen.external) != frozen)
            throw std::runtime_error("design load mismatch");
        std::ofstream meta(out / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
             << build_contract_hash << "\",\"contract_sha256\":\""
             << provenance::hex(provenance::sha256(nd::contract)) << "\",\"external\":\""
             << provenance::hex(frozen.external)
             << "\",\"role\":" << static_cast<unsigned>(frozen.role)
             << ",\"verified_files\":" << proof.files() << ",\"verified_bytes\":" << proof.bytes()
             << ",\"experimental_cases\":0,\"fits\":0,\"bootstrap_replicates\":0,\"activation\":"
                "false,\"G2_closed\":false}\n";
        if (command == "qualify") {
            std::ofstream rows(out / "scalar-controls.csv");
            rows.exceptions(std::ios::failbit | std::ios::badbit);
            rows << "candidate,family,ordinal,return,mdd,exposure,covered_ns,risk_breach_ns\n";
            auto grid = fx::grid();
            for (unsigned id = 1; id <= 13; ++id)
                for (const auto& v : grid[id - 1])
                    rows << std::setprecision(17) << id << ',' << v.family << ',' << v.ordinal
                         << ',' << v.simple_return << ',' << v.mdd << ',' << v.exposure << ','
                         << v.covered_ns << ',' << v.risk_breach_ns << '\n';
            auto selected = nd::select(grid);
            std::ofstream summary(out / "statistics.csv");
            summary << "candidate,metrics_defined,cash_adjusted,sharpe_defined,constraints_ok,"
                       "coverage_ok,rows,censored,faults,breaches,uncovered,mean,sd,sharpe,mean_"
                       "mdd,mdd95,worst_mdd,mean_exposure\n";
            for (unsigned i = 0; i < 13; ++i) {
                summary << i + 1 << ',';
                stats(summary, selected.statistics[i]);
                summary << '\n';
            }
            std::ofstream report(out / "scalar-results.json");
            report << "{\"role\":\"scalar_controls_not_trading_results\",\"candidate\":"
                   << selected.candidate << ",\"baseline\":" << selected.baseline
                   << ",\"lower_index\":" << nd::quantile_index(4095, 1, 60).value
                   << ",\"upper_index\":" << nd::quantile_index(4095, 59, 60).value
                   << ",\"p95_index\":" << nd::quantile_index(128, 95, 100).value
                   << ",\"bootstrap_executed\":false}\n";
        }
        std::cout << "New060 design committed; no activation, experimental quote, fit or bootstrap "
                     "executed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
