#pragma once
#include "research/dataset.hpp"
#include <stdexcept>
#include <vector>

namespace research::data::qualification {
// Fixed, declared plumbing DGP. This is not a market or alpha experiment.
struct Fixture final {
    FeatureConfig features{{100}, {1'000'000}};
    LabelConfig labels{};
    SplitConfig split{{1'030'000'000}, {1'060'000'000}, {1'090'000'000}, {500'000}};
    Time cutoff{1'102'300'000};
    std::vector<Observation> quotes;
    std::vector<LabelRequest> requests;
    std::vector<QuoteMetadata> workspace;
    std::vector<LabelRow> rows;
    explicit Fixture(std::size_t count = 1024) {
        quotes.reserve(count);
        requests.reserve(count);
        FeatureEngine engine(features);
        for (std::size_t i = 0; i < count; ++i) {
            const auto k = static_cast<std::int64_t>(i);
            const Time t{1'000'000'000 + static_cast<std::uint64_t>(i) * 100'000};
            const auto mid = 100'000'000 + ((k * 17) % 31 - 15) * 100;
            const auto half_spread = (1 + k % 3) * 100;
            Observation q{{{1, 1, 1},
                           static_cast<std::uint64_t>(i) + 1,
                           {t.value - 2},
                           t,
                           Quality::valid,
                           i == 0},
                          {mid - half_spread},
                          {mid + half_spread},
                          {100 + k * 7 % 97},
                          {80 + k * 11 % 89}};
            const auto f = engine.observe(q, t);
            if (!f)
                throw std::runtime_error("data fixture features");
            quotes.push_back(q);
            requests.push_back({static_cast<std::uint64_t>(i) + 1, f.value, {t.value + 10}, i});
        }
        workspace.resize(count);
        rows.resize(count);
    }
    void build() {
        if (!make_labels(quotes, requests, labels, cutoff, workspace, rows))
            throw std::runtime_error("data fixture labels");
    }
};
} // namespace research::data::qualification
