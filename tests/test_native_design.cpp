#include "../scenarios/design_fixture.hpp"
#include "research/build.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <unistd.h>
using namespace research;
namespace nd = native_design;
namespace fx = qualification::design;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const std::filesystem::path& p, std::string_view s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
    CHECK(f.good());
}
template <class F> void rejected(F f) {
    bool error{};
    try {
        f();
    } catch (const std::exception&) {
        error = true;
    }
    CHECK(error);
}
int main(int argc, char** argv) {
    try {
        if (argc != 4)
            return 2;
        const std::string group = argv[1];
        std::filesystem::path folder =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(folder);
        const auto inventory = read(argv[3]);
        if (group == "registry" || group == "source" || group == "training" || group == "model" ||
            group == "model_mismatch") {
            CHECK(nd::candidates().size() == 13);
            for (unsigned id = 1; id <= 13; ++id) {
                auto c = nd::candidates()[id - 1];
                CHECK(c.id == id && c.selectable == (id >= 4 && id <= 12));
                auto model = c.policy == nd::Policy::learned ? fx::model(c.model_slot)
                                                             : native_forecast::Config{};
                auto actor = nd::actor_config(id, {3000000000000ULL}, model);
                CHECK(actor.limit == c.limit && actor.liquidate && actor.financing.enabled);
                if (c.selectable) {
                    CHECK(actor.forecast.model_size > 0);
                    rejected([&] { (void)nd::actor_config(id, {1000000000}, model); });
                }
            }
            auto bad = fx::model(1);
            rejected([&] { (void)nd::actor_config(4, {3000000000000ULL}, bad); });
            rejected([&] { (void)nd::actor_config(4, {3000000000000ULL}); });
            rejected([&] { (void)nd::actor_config(1, {3000000000000ULL}, bad); });
            rejected([&] { (void)nd::training_config(3); });
        } else if (group == "cohorts" || group == "clock") {
            CHECK(nd::count(nd::Cohort::train) == 12 && nd::count(nd::Cohort::validation) == 40 &&
                  nd::count(nd::Cohort::reserved) == 128);
            for (auto c : {nd::Cohort::train, nd::Cohort::validation, nd::Cohort::reserved}) {
                std::uint64_t previous{};
                for (unsigned f = 0; f < 8; ++f)
                    for (unsigned n = 0; n < 16; ++n) {
                        auto e = nd::epoch(c, f, n);
                        CHECK(static_cast<bool>(e) ==
                              (n < nd::per_family(c) && ((nd::mask(c) >> f) & 1U)));
                        if (e) {
                            CHECK(!previous || e.value.value - previous == 100000000000ULL);
                            previous = e.value.value;
                        }
                    }
            }
            CHECK(!nd::epoch(static_cast<nd::Cohort>(3), 0, 0));
        } else if (group == "coverage" || group == "coverage_identity" ||
                   group == "coverage_time" || group == "coverage_support") {
            auto p = fx::publication();
            auto check = [&](const PublishedForecast& q) {
                return nd::forecast_coverage(q, {1, 1, 1}, p.model_sha256, 1, 7, {100}, {1000100});
            };
            CHECK(check(p) == 1000000);
            auto q = p;
            q.reason = Status::unavailable;
            CHECK(!check(q));
            q = p;
            q.basis.identity.session = 2;
            CHECK(!check(q));
            q = p;
            q.support = 127;
            CHECK(!check(q));
            q = p;
            q.available = {101};
            CHECK(!check(q));
            q = p;
            q.valid_until = {500099};
            CHECK(check(q) == 500000);
            q = p;
            q.based_on_event = 8;
            CHECK(!check(q));
            q = p;
            q.model_sha256 = {};
            CHECK(!check(q));
            q = p;
            q.mean = std::numeric_limits<double>::infinity();
            CHECK(!check(q));
            Observation o{};
            o.stamp = p.basis;
            o.bid = {100};
            o.ask = {102};
            CHECK(nd::reference_coverage(o, {5000100}, {6000100}) == 1);
        } else if (group == "statistics" || group == "cash" || group == "cash_excess" ||
                   group == "censor" || group == "constraints" || group == "shape" ||
                   group == "numeric" || group == "exposure") {
            auto rows = fx::rows(nd::Cohort::validation, 4),
                 cash = fx::rows(nd::Cohort::validation, 13);
            auto a = nd::aggregate(rows, nd::Cohort::validation, 4, cash);
            CHECK(a.metrics_defined && a.sharpe_defined && a.cash_adjusted && a.coverage_ok &&
                  a.constraints_ok);
            auto raw = nd::aggregate(rows, nd::Cohort::validation, 4);
            CHECK(std::abs(raw.mean - a.mean - .000001) < 1e-14);
            auto c = nd::aggregate(cash, nd::Cohort::validation, 13);
            CHECK(c.metrics_defined && !c.sharpe_defined && !c.cash_adjusted);
            rows[0].censored = true;
            CHECK(!nd::aggregate(rows, nd::Cohort::validation, 4, cash).metrics_defined);
            rows[0].censored = false;
            rows[0].risk_breach_ns = 1;
            CHECK(!nd::aggregate(rows, nd::Cohort::validation, 4, cash).constraints_ok);
            rows[0].risk_breach_ns = 0;
            rows[0].covered_ns = 9499999999ULL;
            CHECK(!nd::aggregate(rows, nd::Cohort::validation, 4, cash).coverage_ok);
            rows[0].covered_ns = 9500000000ULL;
            CHECK(nd::aggregate(rows, nd::Cohort::validation, 4, cash).coverage_ok);
            rows[0].ordinal = 1;
            CHECK(!nd::aggregate(rows, nd::Cohort::validation, 4, cash).metrics_defined);
            rows[0].ordinal = 0;
            rows[0].simple_return = std::numeric_limits<double>::quiet_NaN();
            CHECK(!nd::aggregate(rows, nd::Cohort::validation, 4, cash).metrics_defined);
        } else if (group == "selection" || group == "ties" || group == "stop" ||
                   group == "family_gap" || group == "zero_exposure") {
            auto g = fx::grid();
            auto selected = nd::select(g);
            CHECK(selected.candidate == 7 && selected.baseline == 1 && selected.exposure_gap == 0);
            g[3] = g[6];
            CHECK(nd::select(g).candidate == 4);
            for (auto& row : g[3])
                row.exposure = 1.100001;
            CHECK(nd::select(g).candidate == 7);
            for (unsigned i = 3; i < 12; ++i)
                for (auto& row : g[i])
                    row.simple_return = -.01;
            CHECK(nd::select(g).candidate == 0);
        } else if (group == "quantiles") {
            CHECK(nd::quantile_index(4095, 1, 60).value == 68 &&
                  nd::quantile_index(4095, 59, 60).value == 4026 &&
                  nd::quantile_index(128, 95, 100).value == 121);
            CHECK(!nd::quantile_index(0, 1, 60) && !nd::quantile_index(4096, 1, 60) &&
                  !nd::quantile_index(10, 0, 60));
        } else if (group == "goal" || group == "goal_inconclusive" || group == "tail") {
            auto a = fx::rows(nd::Cohort::reserved, 7, .03, .01),
                 b = fx::rows(nd::Cohort::reserved, 1, .01, .02),
                 cash = fx::rows(nd::Cohort::reserved, 13);
            auto selected = nd::select(fx::grid());
            nd::Bounds bounds{true, 4095, .01, .1, -.001};
            CHECK(nd::assess_reserved(a, b, cash, selected, bounds) == nd::Goal::criteria_met);
            bounds.net_lower = 0;
            CHECK(nd::assess_reserved(a, b, cash, selected, bounds) == nd::Goal::not_demonstrated);
            bounds.net_lower = .01;
            bounds.replicates = 4094;
            CHECK(nd::assess_reserved(a, b, cash, selected, bounds) == nd::Goal::inconclusive);
            bounds.replicates = 4095;
            a[0].mdd = .03;
            CHECK(nd::assess_reserved(a, b, cash, selected, bounds) == nd::Goal::not_demonstrated);
        } else if (group == "components" || group == "spec") {
            auto a = nd::components();
            CHECK(a.size() == 18 && nd::specification().starts_with("RPNATIVECOMPARATIVE060\n"));
            for (auto& x : a)
                CHECK(!x.bytes.empty());
            CHECK(nd::reference_inventory().find("99489ad506d008320c4eb4ed80e2f98a9a5f1a531ff52995b"
                                                 "a57c84e4b4944aa  delivery_integrity.json\n") !=
                  std::string_view::npos);
        } else {
            auto proof = folder / "proof";
            std::filesystem::create_directory(proof);
            write(proof / "a", "public small fixture");
            auto line = provenance::hex(nd::file_hash(proof / "a")) + "  a\n";
            auto verified = nd::verify_inventory(proof, line, provenance::sha256(line));
            CHECK(verified.files() == 1 && !verified.reference059());
            if (group == "inventory" || group == "paths" || group == "extra" ||
                group == "symlink") {
                auto traversal = provenance::hex(nd::file_hash(proof / "a")) + "  ../a\n";
                rejected([&] {
                    (void)nd::verify_inventory(proof, traversal, provenance::sha256(traversal));
                });
                write(proof / "extra", "x");
                rejected(
                    [&] { (void)nd::verify_inventory(proof, line, provenance::sha256(line)); });
                std::filesystem::remove(proof / "extra");
                std::filesystem::create_symlink(proof / "a", proof / "link");
                rejected(
                    [&] { (void)nd::verify_inventory(proof, line, provenance::sha256(line)); });
            } else {
                auto dir = folder / "frozen";
                auto frozen = nd::freeze_fixture(dir, inventory, verified);
                CHECK(nd::load(dir, frozen.external) == frozen &&
                      frozen.role == nd::Role::public_fixture);
                rejected([&] { (void)nd::freeze_fixture(dir, inventory, verified); });
                rejected(
                    [&] { (void)nd::freeze_reserved(folder / "forbidden", inventory, verified); });
                CHECK(!std::filesystem::exists(folder / "forbidden"));
                if (group == "corruption") {
                    write(dir / "specification.txt", "altered");
                    rejected([&] { (void)nd::load(dir, frozen.external); });
                }
                if (group == "external") {
                    auto wrong = frozen.external;
                    wrong[0] ^= 1;
                    rejected([&] { (void)nd::load(dir, wrong); });
                }
                if (group == "root") {
                    write(dir / "seed.root", std::string(32, 'x'));
                    rejected([&] { (void)nd::load(dir, frozen.external); });
                }
            }
        }
        std::filesystem::remove_all(folder);
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
