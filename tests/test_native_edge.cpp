#include "research/native_edge.hpp"
#include <cmath>
#include <iostream>
#include <limits>
using namespace research;
namespace ne = native_edge;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
constexpr Time epoch{3000000000000ULL};
ns::Quote quote(unsigned n, const std::string& group) {
    ns::Quote q{};
    q.tick = n;
    q.event = {epoch.value + n * ns::cadence};
    q.available = {q.event.value + 205};
    q.segment = n < ns::warmup               ? ns::Segment::warmup
                : n < ns::warmup + ns::score ? ns::Segment::score
                                             : ns::Segment::liquidation;
    auto mid = 10000;
    if ((group == "long" || group == "latency" || group == "short" || group == "win") &&
        n >= ns::warmup + 500)
        mid += group == "short" ? -1 : group == "win" ? 3 : 1;
    if (group == "cutoff" && q.segment == ns::Segment::liquidation)
        mid += 64;
    const auto half = group == "spread" && n >= ns::warmup + 500 && n < ns::warmup + 600 ? 4 : 1;
    q.bid = mid - half;
    q.ask = mid + half;
    q.bid_size = q.segment == ns::Segment::warmup ? 1000 : 550;
    q.ask_size = q.segment == ns::Segment::warmup ? 100 : 550;
    q.executed_bid = q.segment == ns::Segment::warmup ? 0 : 5;
    q.executed_ask = q.segment == ns::Segment::warmup ? 1 : 5;
    return q;
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string g = argv[1];
        ne::Collector c(epoch);
        if (g == "epoch") {
            ne::Collector bad({1}), overflow({static_cast<std::uint64_t>(INT64_MAX)});
            CHECK(bad.observe(quote(0, g)) == Status::invalid &&
                  overflow.observe(quote(0, g)) == Status::invalid);
        } else if (g == "outside") {
            auto q = quote(0, g);
            ne::Prediction p{q.available, .03, .0004, .001};
            CHECK(c.observe(q, &p) == Status::invalid);
        } else if (g == "gap" || g == "duplicate" || g == "clock" || g == "partial") {
            CHECK(c.observe(quote(0, g)) == Status::ok);
            if (g != "partial") {
                auto q = quote(g == "duplicate" ? 0 : g == "gap" ? 2 : 1, g);
                if (g == "clock") {
                    ++q.event.value;
                    ++q.available.value;
                }
                CHECK(c.observe(q) != Status::ok);
                CHECK(c.observe(quote(1, g)) != Status::ok);
            }
            CHECK(c.finish().status != Status::ok);
        } else {
            const bool bad =
                g == "future" || g == "nan" || g == "variance" || g == "ambiguity" || g == "bounds";
            for (unsigned n = 0; n < ns::total; ++n) {
                const auto q = quote(n, g);
                ne::Prediction p{q.available,
                                 g == "short"      ? -.03
                                 : g == "gate"     ? .022
                                 : g == "equality" ? .02
                                 : g == "zero"     ? 0
                                                   : .03,
                                 .0004, .001};
                const ne::Prediction* ptr = nullptr;
                if (g == "equality")
                    p.variance = p.ambiguity = 0;
                if (q.segment == ns::Segment::score && g != "missing" &&
                    (g != "alternating" || (n - ns::warmup) % 2 == 0))
                    ptr = &p;
                if (ptr && bad) {
                    if (g == "future")
                        ++p.at.value;
                    if (g == "bounds")
                        p.mean = 1001;
                    if (g == "nan")
                        p.mean = std::numeric_limits<double>::quiet_NaN();
                    if (g == "variance")
                        p.variance = -1;
                    if (g == "ambiguity")
                        p.ambiguity = -1;
                    CHECK(c.observe(q, ptr) == Status::invalid && c.observe(q) == Status::invalid);
                    break;
                }
                CHECK(c.observe(q, ptr) == Status::ok);
            }
            const auto m = c.finish();
            if (bad)
                CHECK(m.status == Status::invalid && !m.cells[0].defined);
            else {
                CHECK(m.status == Status::ok && m.quotes == ns::total && m.requested == 10000 &&
                      m.mature == 8750 && m.excluded == 1250);
                const auto support = g == "missing" ? 0U : g == "alternating" ? 4375U : 8750U;
                CHECK(m.common_available == support);
                for (unsigned l = 0; l < 3; ++l)
                    for (unsigned f = 0; f < 3; ++f) {
                        const auto& x = m.cells[l * 3 + f];
                        CHECK(x.supported == support && x.defined == (support > 0));
                        if (!support) {
                            CHECK(!x.probe_defined && !x.gate_defined);
                            continue;
                        }
                        CHECK(x.probes == (g == "zero" ? 0 : support));
                        if (g == "zero") {
                            CHECK(!x.probe_defined && !x.gate_defined && x.mse == 0);
                            continue;
                        }
                        const auto moves =
                            (g == "long" || g == "short" || g == "latency" || g == "win")
                                ? 500 - ne::latencies[l]
                                : 0;
                        const auto gross =
                            (g == "win" ? .03 : .01) * static_cast<double>(moves) / 8750;
                        const auto cost =
                            .02 + 2 * ne::fees[f] + (g == "spread" ? .03 * 100 / 8750 : 0);
                        CHECK(std::abs(x.signed_mid - gross) < 1e-14 &&
                              std::abs(x.quoted_cost - cost) < 1e-14 &&
                              std::abs(x.net - (gross - cost)) < 1e-14);
                        CHECK(x.wins == (g == "win" ? moves : 0));
                        CHECK(x.gated == (g == "equality" || (g == "gate" && f > 0) ? 0
                                          : g == "spread"                           ? support - 100
                                                                                    : support));
                        CHECK(x.gate_defined == (x.gated > 0));
                        if (x.gated)
                            CHECK(std::abs(x.gated_net -
                                           (g == "spread"
                                                ? -.02 - 2 * ne::fees[f] -
                                                      (l == 0 ? 0 : .03 * 100 / (8750 - 100))
                                                : x.net)) < 1e-14);
                        if (g == "long" || g == "short" || g == "latency" || g == "win")
                            CHECK(std::abs(x.mse - (.0009 - (g == "win" ? .0009 : .0005) *
                                                                static_cast<double>(moves) /
                                                                8750)) < 1e-14);
                    }
                CHECK(c.observe(quote(0, g)) != Status::ok && !c.finish().cells[0].defined);
            }
        }
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
