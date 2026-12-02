#include "../scenarios/data_fixture.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace research;
using namespace research::data;
using research::data::qualification::Fixture;
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
Observation quote(std::uint64_t seq = 1, std::uint64_t t = 100, bool snapshot = true) {
    return {{{1, 1, 1}, seq, {t}, {t}, Quality::valid, snapshot}, {100}, {110}, {10}, {20}};
}
void features() {
    for (std::int64_t b = 99; b <= 101; ++b)
        for (std::int64_t a = 109; a <= 111; ++a)
            for (std::int64_t bs = 0; bs <= 12; ++bs)
                for (std::int64_t as = 0; as <= 12; ++as) {
                    FeatureEngine e;
                    const auto old = quote();
                    CHECK(e.observe(old, {100}));
                    auto next = quote(2, 101, false);
                    next.bid = {b};
                    next.ask = {a};
                    next.bid_size = {bs};
                    next.ask_size = {as};
                    // Four-indicator oracle differs from production branch form.
                    const auto expected = (b >= 100 ? bs : 0) - (b <= 100 ? 10 : 0) -
                                          (a <= 110 ? as : 0) + (a >= 110 ? 20 : 0);
                    const auto out = e.observe(next, {101});
                    CHECK(out && out.value.ofi_event.value == expected);
                    CHECK(out.value.ofi_since_snapshot.value == expected);
                    CHECK(out.value.spread.value == a - b);
                    CHECK(out.value.imbalance_known == (bs + as > 0));
                    if (bs + as > 0)
                        CHECK(std::abs(out.value.imbalance - static_cast<double>(bs - as) /
                                                                 static_cast<double>(bs + as)) <
                              1e-15);
                    CHECK(e.current({101}).value == out.value);
                }
}
void faults() {
    FeatureEngine e({{2}, {10}});
    auto q = quote();
    CHECK(e.observe(q, {100}));
    CHECK(e.current({110}));
    CHECK(e.current({111}).status == Status::stale);
    CHECK(e.observe(q, {101}).status == Status::duplicate);
    q.bid_size = {11};
    CHECK(e.observe(q, {101}).status == Status::conflict);
    CHECK(!e.current({101}));
    q = quote(2, 102, false);
    CHECK(e.observe(q, {102}).status == Status::gap);
    q.stamp.full_snapshot = true;
    CHECK(e.observe(q, {102}).value.ofi_since_snapshot.value == 0);
    q = quote(4, 103, false);
    CHECK(e.observe(q, {103}).status == Status::gap);
    q.stamp.full_snapshot = true;
    CHECK(e.observe(q, {103}));
    q = quote(5, 104, false);
    q.bid = {101};
    CHECK(e.observe(q, {104}).status == Status::invalid);
    q = quote(6, 105);
    q.stamp.identity.generation = 2;
    CHECK(e.observe(q, {104}).status == Status::future);
    CHECK(e.observe(q, {105}));
    q = quote(7, 106, false);
    q.stamp.identity.generation = 2;
    CHECK(e.observe(q, {117}).status == Status::stale);
    FeatureEngine big;
    q = quote();
    q.ask_size = {INT64_MAX};
    q.bid_size = {INT64_MAX};
    CHECK(big.observe(q, {100}).value.imbalance == 0);
    q = quote(2, 101, false);
    q.bid = {101};
    q.ask = {111};
    q.bid_size = {INT64_MAX};
    CHECK(big.observe(q, {101}).status == Status::overflow);
    CHECK(!big.current({101}));
    FeatureEngine end({{1}, {20}});
    q = quote(1, UINT64_MAX - 10);
    CHECK(end.observe(q, q.stamp.available).status == Status::overflow);
}
void oracle() {
    std::array<BookLevel, 6> levels{{{Side::buy, {99}, {50}},
                                     {Side::sell, {112}, {80}},
                                     {Side::buy, {100}, {3}},
                                     {Side::sell, {110}, {7}},
                                     {Side::buy, {100}, {4}},
                                     {Side::sell, {110}, {5}}}};
    auto o = top_from_levels(levels, quote().stamp);
    CHECK(o && o.value.bid_size.value == 7 && o.value.ask_size.value == 12);
    levels[2].size = {1}; // partial cancellation
    levels[3].size = {0}; // full execution
    o = top_from_levels(levels, quote().stamp);
    CHECK(o && o.value.bid_size.value == 5 && o.value.ask_size.value == 5);
    levels[4].size = {0};
    levels[2].size = {0}; // remove best, expose lower level
    o = top_from_levels(levels, quote().stamp);
    CHECK(o && o.value.bid.value == 99 && o.value.bid_size.value == 50);
    std::reverse(levels.begin(), levels.end());
    CHECK(top_from_levels(levels, quote().stamp).value == o.value);
    for (auto& l : levels)
        if (l.side == Side::sell)
            l.size = {0};
    CHECK(top_from_levels(levels, quote().stamp).status == Status::unavailable);
    levels[0] = {Side::buy, {99}, {INT64_MAX}};
    levels[1] = {Side::buy, {99}, {1}};
    levels[2] = {Side::sell, {110}, {1}};
    CHECK(top_from_levels(levels, quote().stamp).status == Status::overflow);
    const std::array<BookLevel, 4> deep{{{Side::buy, {99}, {INT64_MAX}},
                                         {Side::buy, {99}, {INT64_MAX}},
                                         {Side::buy, {100}, {3}},
                                         {Side::sell, {110}, {4}}}};
    CHECK(top_from_levels(deep, quote().stamp).value.bid_size.value == 3);
}
void labels() {
    Fixture f(40);
    f.build();
    const auto& r = f.rows[0];
    CHECK(r.status == LabelStatus::mature && r.entry_index == 3 && r.exit_index == 8);
    const auto& a = f.quotes[3];
    const auto& b = f.quotes[8];
    CHECK(r.mid_change_twice == b.bid.value + b.ask.value - a.bid.value - a.ask.value);
    CHECK(r.long_net.value == b.bid.value - a.ask.value - 200);
    CHECK(r.short_net.value == a.bid.value - b.ask.value - 200);
    CHECK(r.mature_at == b.stamp.available && r.exit_due.value == a.stamp.available.value + 500000);
    f.labels.latency = {0};
    f.requests[0].decision = f.quotes[0].stamp.available;
    f.build();
    CHECK(f.rows[0].entry_index == 0 && f.rows[0].exit_index == 5);
    f.labels.horizon = {1};
    f.build();
    CHECK(f.rows[0].exit_index == 1);
    f.labels.fee_per_side = {INT64_MAX};
    f.build();
    CHECK(f.rows[0].status == LabelStatus::overflow);
    CHECK(make_labels(f.quotes, f.requests, {}, f.cutoff, {}, f.rows).status == Status::capacity);
    f.requests[1].id = f.requests[0].id;
    CHECK(make_labels(f.quotes, f.requests, {}, f.cutoff, f.workspace, f.rows).status ==
          Status::invalid);
    Fixture tied(20);
    FeatureEngine engine(tied.features);
    for (std::size_t i = 0; i < tied.quotes.size(); ++i) {
        auto& q = tied.quotes[i];
        if (i < 3)
            q.stamp.available = tied.quotes[0].stamp.available;
        const auto s = engine.observe(q, q.stamp.available);
        CHECK(s);
        tied.requests[i].features = s.value;
        tied.requests[i].decision = q.stamp.available;
    }
    tied.labels.latency = {0};
    tied.build();
    CHECK(tied.rows[0].entry_index == 0 && tied.rows[1].entry_index == 1 &&
          tied.rows[2].entry_index == 2);
}
void causality() {
    Fixture f(40);
    f.cutoff = f.quotes[12].stamp.available;
    f.build();
    const auto before = f.rows;
    CHECK(before[0].status == LabelStatus::mature);
    CHECK(before[5].status == LabelStatus::pending_exit);
    for (std::size_t i = 13; i < f.quotes.size(); ++i) {
        f.quotes[i].bid.value = -100;
        f.quotes[i].stamp.sequence = 0;
    }
    f.build();
    for (std::size_t i = 0; i <= 12; ++i) {
        CHECK(f.rows[i].status == before[i].status);
        CHECK(f.rows[i].mid_change_twice == before[i].mid_change_twice);
        CHECK(f.rows[i].entry_index == before[i].entry_index &&
              f.rows[i].exit_index == before[i].exit_index);
    }
    Fixture gap(40);
    gap.quotes[4].stamp.sequence += 1;
    gap.quotes[6].stamp.full_snapshot = true;
    FeatureEngine recovered(gap.features);
    for (std::size_t i = 6; i < gap.quotes.size(); ++i) {
        const auto rebuilt = recovered.observe(gap.quotes[i], gap.quotes[i].stamp.available);
        CHECK(rebuilt);
        gap.requests[i].features = rebuilt.value;
    }
    gap.build();
    CHECK(gap.rows[0].status == LabelStatus::discontinuity);
    CHECK(gap.rows[6].status == LabelStatus::mature);
    gap.requests[6].features.quote.bid.value += 1;
    gap.build();
    CHECK(gap.rows[6].status == LabelStatus::invalid_features);
    Fixture zero(40);
    zero.quotes[4].bid_size = {0};
    zero.build();
    CHECK(zero.rows[0].status == LabelStatus::discontinuity);
    Fixture timeout(40);
    timeout.labels.max_wait = {1};
    timeout.build();
    CHECK(timeout.rows[0].status == LabelStatus::entry_timeout);
    Fixture pending(40);
    pending.cutoff = pending.quotes[0].stamp.available;
    pending.requests[0].decision = pending.cutoff;
    pending.build();
    CHECK(pending.rows[0].status == LabelStatus::pending_entry);
}
void split() {
    Fixture f;
    f.build();
    std::array<std::size_t, 4> counts{};
    std::size_t purged{}, embargo{};
    for (const auto& r : f.rows) {
        const auto m = membership(r, f.split);
        ++counts[static_cast<std::size_t>(m.fold)];
        purged += m.reason == Exclusion::purged;
        embargo += m.reason == Exclusion::embargo;
        if (m.fold == Fold::train)
            CHECK(r.mature_at.value < f.split.validation_begin.value);
        if (m.fold == Fold::validation)
            CHECK(r.mature_at.value < f.split.test_begin.value);
        if (m.fold == Fold::test)
            CHECK(r.mature_at.value < f.split.test_end.value);
    }
    CHECK(counts[1] > 200 && counts[2] > 200 && counts[3] > 200 && purged > 0 && embargo == 10);
    const auto n = fit_normalizer(f.rows, f.split);
    CHECK(n && n.value.count == counts[1]);
    CHECK(n.value.training_until.value < n.value.fitted_before.value);
    std::array<long double, feature_count> sum{}, square{};
    for (const auto& row : f.rows)
        if (membership(row, f.split).fold == Fold::train) {
            const auto x = normalize(row.request.features, n.value);
            CHECK(x);
            for (std::size_t j = 0; j < feature_count; ++j) {
                sum[j] += x.value[j];
                square[j] += x.value[j] * x.value[j];
            }
        }
    for (std::size_t j = 0; j < feature_count; ++j) {
        CHECK(std::abs(sum[j] / n.value.count) < 1e-12);
        CHECK(std::abs(square[j] / n.value.count - 1) < 1e-12);
    }
    for (auto& row : f.rows)
        if (membership(row, f.split).fold != Fold::train) {
            row.request.features.imbalance = .99;
            row.request.features.ofi_event = {1000000};
        }
    const auto other = fit_normalizer(f.rows, f.split);
    CHECK(other && other.value.mean == n.value.mean && other.value.scale == n.value.scale);
    CHECK(!valid_split({{10}, {20}, {30}, {10}}));
    CHECK(!fit_normalizer({}, f.split));
    auto invalid = n.value;
    invalid.scale[0] = 0;
    CHECK(!normalize(f.rows[0].request.features, invalid));
    Fixture constant;
    constant.build();
    for (auto& row : constant.rows)
        row.request.features = constant.requests.front().features;
    const auto fixed = fit_normalizer(constant.rows, constant.split);
    CHECK(fixed && fixed.value.scale == FeatureVector{1, 1, 1, 1});
    CHECK(normalize(constant.requests.front().features, fixed.value).value == FeatureVector{});
}
void invariance() {
    Fixture base, scaled;
    base.build();
    scaled.features.tick.value *= 2;
    scaled.labels.fee_per_side.value *= 2;
    FeatureEngine engine(scaled.features);
    for (std::size_t i = 0; i < scaled.quotes.size(); ++i) {
        auto& q = scaled.quotes[i];
        q.bid.value *= 2;
        q.ask.value *= 2;
        q.bid_size.value *= 3;
        q.ask_size.value *= 3;
        const auto f = engine.observe(q, q.stamp.available);
        CHECK(f);
        scaled.requests[i].features = f.value;
        CHECK(f.value.ofi_event.value == 3 * base.requests[i].features.ofi_event.value);
        CHECK(f.value.spread_ticks == base.requests[i].features.spread_ticks);
    }
    scaled.build();
    const auto a = fit_normalizer(base.rows, base.split);
    const auto b = fit_normalizer(scaled.rows, scaled.split);
    CHECK(a && b && a.value.count == b.value.count);
    for (std::size_t i = 0; i < scaled.rows.size(); ++i) {
        const auto& x = base.rows[i];
        const auto& y = scaled.rows[i];
        CHECK(x.status == y.status && membership(x, base.split) == membership(y, scaled.split));
        if (x.status == LabelStatus::mature) {
            CHECK(y.mid_change_twice == x.mid_change_twice * 2);
            CHECK(y.long_net.value == x.long_net.value * 2 &&
                  y.short_net.value == x.short_net.value * 2);
        }
        const auto ax = normalize(x.request.features, a.value);
        const auto bx = normalize(y.request.features, b.value);
        CHECK(ax && bx);
        for (std::size_t j = 0; j < feature_count; ++j)
            CHECK(std::abs(ax.value[j] - bx.value[j]) < 1e-12);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group = argv[1];
        if (group == "features")
            features();
        else if (group == "faults")
            faults();
        else if (group == "oracle")
            oracle();
        else if (group == "labels")
            labels();
        else if (group == "causality")
            causality();
        else if (group == "split")
            split();
        else if (group == "invariance")
            invariance();
        else
            return 2;
        std::cout << group << ": " << checks << " checks\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
