#include "research/native_calibration.hpp"
#include <cmath>
#include <iostream>
#include <limits>
using namespace research;
namespace nc = native_calibration;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(#__VA_ARGS__);                                                \
    } while (false)
ns::Quote quote(unsigned n) {
    ns::Quote q{};
    q.tick = n;
    q.event = {3000000000000ULL + n * ns::cadence};
    q.available = {q.event.value + 205};
    q.segment = n < ns::warmup               ? ns::Segment::warmup
                : n < ns::warmup + ns::score ? ns::Segment::score
                                             : ns::Segment::liquidation;
    auto mid = 10000 + (n >= ns::warmup + 500 ? 1 : 0);
    q.bid = mid - 1;
    q.ask = mid + 1;
    q.bid_size = q.segment == ns::Segment::warmup ? 1000 : 550;
    q.ask_size = q.segment == ns::Segment::warmup ? 100 : 550;
    q.executed_ask = q.segment == ns::Segment::warmup ? 1 : 5;
    q.executed_bid = q.segment == ns::Segment::warmup ? 0 : 5;
    return q;
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        std::string group = argv[1];
        nc::Collector c({3000000000000ULL});
        if (group == "epoch") {
            nc::Collector bad({1});
            CHECK(bad.observe(quote(0)) == Status::invalid);
        } else if (group == "gap" || group == "duplicate" || group == "clock" ||
                   group == "partial") {
            CHECK(c.observe(quote(0)) == Status::ok);
            auto q = quote(group == "duplicate" ? 0 : group == "gap" ? 2 : 1);
            if (group == "clock") {
                ++q.event.value;
                ++q.available.value;
            }
            if (group != "partial") {
                CHECK(c.observe(q) != Status::ok);
                CHECK(c.observe(quote(1)) != Status::ok);
            }
            CHECK(c.finish().status != Status::ok);
        } else {
            for (unsigned i = 0; i < ns::total; ++i) {
                auto q = quote(i);
                nc::Prediction p{};
                const nc::Prediction* ptr = nullptr;
                if (q.segment == ns::Segment::score && group != "missing") {
                    const auto j = i - ns::warmup;
                    p.mean = group == "perfect" ? (j < 400 ? .01 : 0) : 0;
                    p.variance = .0004;
                    p.q10 = p.mean - .001;
                    p.q50 = p.mean;
                    p.q90 = p.mean + .001;
                    ptr = &p;
                    if (group == "alternating" && j % 2)
                        ptr = nullptr;
                    if (group == "nan")
                        p.mean = std::numeric_limits<double>::quiet_NaN();
                    if (group == "variance")
                        p.variance = -1;
                    if (group == "quantiles")
                        p.q10 = 1;
                    if (group == "nan" || group == "variance" || group == "quantiles") {
                        CHECK(c.observe(q, ptr) == Status::invalid);
                        CHECK(c.observe(q, nullptr) == Status::invalid);
                        CHECK(c.finish().status == Status::invalid);
                        break;
                    }
                }
                CHECK(c.observe(q, ptr) == Status::ok);
            }
            if (group != "nan" && group != "variance" && group != "quantiles") {
                const auto m = c.finish();
                CHECK(m.status == Status::ok && m.mature == 8900 && m.unmature == 1100 &&
                      m.requested == 10000);
                CHECK(std::abs(m.zero_mse_all - 400 * .0001 / 8900) < 1e-15);
                if (group == "missing")
                    CHECK(m.supported == 0 && m.available == 0);
                else if (group == "perfect")
                    CHECK(m.supported == 8900 && m.mse == 0 && m.bias == 0 && m.inside80 == 8900 &&
                          std::abs(m.pinball10 - .0001) < 1e-15);
                else if (group == "alternating")
                    CHECK(m.supported == 4450 && m.available == 5000 &&
                          std::abs(m.mse - 200 * .0001 / 4450) < 1e-15);
                else
                    CHECK(group == "zero" && m.supported == 8900 && m.mse == m.zero_mse_supported &&
                          m.inside80 == 8500);
                CHECK(c.observe(quote(0)) != Status::ok);
            }
        }
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
