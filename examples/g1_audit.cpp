#include "../scenarios/g1_fixture.hpp"
#include "research/source_report.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
void csv(const std::filesystem::path& p, const std::vector<G1Row>& rows) {
    std::ofstream f(p);
    f << "step";
    for (auto name : g1_columns)
        f << ',' << name;
    f << '\n';
    for (const auto& r : rows) {
        f << r.label;
        for (auto n : r.values)
            f << ',' << n;
        f << '\n';
    }
}
void matrix(const std::filesystem::path& dir, bool parent, bool hold) {
    g1_require(std::filesystem::create_directory(dir), "New G1 matrix directory required");
    auto base = g1_config(parent, hold);
    MemoryRecordedRuntime reference(base);
    G1Scenario<MemoryRecordedRuntime> scenario(reference, {}, parent);
    scenario.run();
    csv(dir / "reference.csv", scenario.rows);
    std::size_t cases{};
    std::ofstream inventory(dir / "matrix.csv");
    inventory << "case,money_num,money_den,qty_num,qty_den,tick_divisor,lot_divisor,rows\n";
    const std::array<Rational, 3> factors{{{1, 2}, {1, 1}, {2, 1}}};
    for (auto a : factors)
        for (auto b : factors)
            for (auto grid : {1U, 2U}) {
                UnitTransform scale{a, b, grid, grid};
                auto cfg = rescale_source_config(base, scale, 1000 + cases);
                g1_require(static_cast<bool>(cfg), "G1 configuration scale");
                MemoryRecordedRuntime r(cfg.value);
                G1Scenario<MemoryRecordedRuntime> current(r, scale, parent);
                current.run();
                g1_require(current.rows == scenario.rows, "G1 normalized economic state differs");
                csv(dir / ("case_" + std::to_string(cases) + ".csv"), current.rows);
                inventory << cases << ',' << a.numerator << ',' << a.denominator << ','
                          << b.numerator << ',' << b.denominator << ',' << grid << ',' << grid
                          << ',' << current.rows.size() << '\n';
                ++cases;
            }
    MemoryRecordedRuntime gap(base);
    G1Scenario<MemoryRecordedRuntime> fault(gap, {}, parent);
    fault.run(false, true);
    csv(dir / "gap.csv", fault.rows);
    MemoryRecordedRuntime delayed(base);
    G1Scenario<MemoryRecordedRuntime> deferred(delayed, {}, parent);
    deferred.run(false, false, true);
    csv(dir / "deferred.csv", deferred.rows);
    std::ofstream report(dir / "report.json");
    report << "{\"source_hash\":\"" << source_hash << "\",\"cases\":" << cases
           << ",\"integer_equality\":true,\"rows_per_case\":" << scenario.rows.size()
           << ",\"hard_gap_cases\":1,\"deferred_cases\":1}\n";
    std::cout << cases << " normalized cases and one hard fault passed\n";
}
void capture(const std::filesystem::path& dir, bool parent, bool hold) {
    g1_require(std::filesystem::create_directory(dir), "New G1 capture directory required");
    auto r = DurableRecordedRuntime::create(dir / "full.source", dir / "full.account",
                                            g1_config(parent, hold));
    G1Scenario<DurableRecordedRuntime> scenario(*r, {}, parent);
    scenario.run(true);
    csv(dir / "boundaries.csv", scenario.rows);
    std::ofstream report(dir / "full.json");
    g1_report(report, *r);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 5)
            return 2;
        const std::string op = argv[1];
        const bool parent = std::string(argv[3]) == "parent", hold = std::string(argv[4]) == "hold";
        if (op == "matrix")
            matrix(argv[2], parent, hold);
        else if (op == "capture")
            capture(argv[2], parent, hold);
        else
            return 2;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
