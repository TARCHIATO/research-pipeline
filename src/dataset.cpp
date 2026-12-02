#include "research/dataset.hpp"
#include <algorithm>
#include <cmath>

namespace research::data {
Result<std::size_t> make_labels(std::span<const Observation> quotes,
                                std::span<const LabelRequest> requests, const LabelConfig& c,
                                Time cutoff, std::span<QuoteMetadata> workspace,
                                std::span<LabelRow> output) noexcept {
    if (c.horizon.value == 0 || c.max_quote_gap.value == 0 || c.fee_per_side.value < 0)
        return {{}, Status::invalid};
    if (workspace.size() < quotes.size() || output.size() < requests.size())
        return {{}, Status::capacity};
    std::size_t n{};
    std::uint64_t segment{};
    bool ready{};
    for (; n < quotes.size() && quotes[n].stamp.available.value <= cutoff.value; ++n) {
        const auto& o = quotes[n];
        workspace[n].segment = 0;
        if (n != 0 && o.stamp.available.value < quotes[n - 1].stamp.available.value)
            return {{}, Status::invalid};
        if (!valid_quote(o) || o.bid_size.value == 0 || o.ask_size.value == 0) {
            ready = false;
            continue;
        }
        if (o.stamp.full_snapshot) {
            ++segment;
            ready = true;
        } else if (n == 0 || !ready || o.stamp.identity != quotes[n - 1].stamp.identity ||
                   quotes[n - 1].stamp.sequence == UINT64_MAX ||
                   o.stamp.sequence != quotes[n - 1].stamp.sequence + 1 ||
                   o.stamp.available.value - quotes[n - 1].stamp.available.value >
                       c.max_quote_gap.value) {
            ready = false;
        }
        if (ready)
            workspace[n].segment = segment;
    }
    std::size_t entry{}, exit{};
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& row = output[i];
        row = {};
        row.request = req;
        if (i != 0 &&
            (req.decision.value < requests[i - 1].decision.value || req.id <= requests[i - 1].id ||
             req.source_index < requests[i - 1].source_index))
            return {{}, Status::invalid};
        const auto& f = req.features;
        if (req.id == 0 || !feature_vector(f) || f.computed.value < f.quote.stamp.available.value ||
            f.computed.value > req.decision.value || f.valid_until.value < req.decision.value ||
            req.decision.value > cutoff.value)
            continue;
        // Explicit source index disambiguates equal availability timestamps
        // and binds the feature provenance in O(1), without trusting its BBO.
        const auto basis = req.source_index;
        if (basis >= n || quotes[basis] != f.quote || workspace[basis].segment == 0)
            continue;
        row.basis_index = basis;
        const auto due = advance(req.decision, c.latency);
        if (!due) {
            row.status = LabelStatus::overflow;
            continue;
        }
        row.entry_due = due.value;
        entry = std::max(entry, basis);
        while (entry < n && quotes[entry].stamp.available.value < row.entry_due.value)
            ++entry;
        if (entry == n) {
            row.status = cutoff.value >= row.entry_due.value &&
                                 cutoff.value - row.entry_due.value >= c.max_wait.value
                             ? LabelStatus::entry_timeout
                             : LabelStatus::pending_entry;
            continue;
        }
        row.entry_index = entry;
        if (quotes[entry].stamp.available.value - row.entry_due.value > c.max_wait.value) {
            row.status = LabelStatus::entry_timeout;
            continue;
        }
        if (workspace[entry].segment != workspace[basis].segment) {
            row.status = LabelStatus::discontinuity;
            continue;
        }
        const auto end = advance(quotes[entry].stamp.available, c.horizon);
        if (!end) {
            row.status = LabelStatus::overflow;
            continue;
        }
        row.exit_due = end.value;
        exit = std::max(exit, entry);
        while (exit < n && quotes[exit].stamp.available.value < row.exit_due.value)
            ++exit;
        if (exit == n) {
            row.status = cutoff.value >= row.exit_due.value &&
                                 cutoff.value - row.exit_due.value >= c.max_wait.value
                             ? LabelStatus::exit_timeout
                             : LabelStatus::pending_exit;
            continue;
        }
        row.exit_index = exit;
        if (quotes[exit].stamp.available.value - row.exit_due.value > c.max_wait.value) {
            row.status = LabelStatus::exit_timeout;
            continue;
        }
        if (workspace[exit].segment != workspace[basis].segment) {
            row.status = LabelStatus::discontinuity;
            continue;
        }
        const auto& a = quotes[entry];
        const auto& b = quotes[exit];
        std::int64_t bid_diff{}, ask_diff{}, fee{};
        if (!checked_sub(b.bid.value, a.bid.value, bid_diff) ||
            !checked_sub(b.ask.value, a.ask.value, ask_diff) ||
            !checked_add(bid_diff, ask_diff, row.mid_change_twice) ||
            !checked_add(c.fee_per_side.value, c.fee_per_side.value, fee) ||
            !checked_sub(b.bid.value, a.ask.value, row.long_net.value) ||
            !checked_sub(row.long_net.value, fee, row.long_net.value) ||
            !checked_sub(a.bid.value, b.ask.value, row.short_net.value) ||
            !checked_sub(row.short_net.value, fee, row.short_net.value)) {
            row.status = LabelStatus::overflow;
            continue;
        }
        row.mature_at = b.stamp.available;
        row.status = LabelStatus::mature;
    }
    return {requests.size(), Status::ok};
}
bool valid_split(const SplitConfig& c) noexcept {
    return c.validation_begin.value > 0 && c.validation_begin.value < c.test_begin.value &&
           c.test_begin.value < c.test_end.value &&
           c.embargo.value < c.test_begin.value - c.validation_begin.value &&
           c.embargo.value < c.test_end.value - c.test_begin.value;
}
Membership membership(const LabelRow& row, const SplitConfig& c) noexcept {
    if (!valid_split(c))
        return {Fold::excluded, Exclusion::outside};
    if (row.status != LabelStatus::mature || row.version != label_schema ||
        row.mature_at.value < row.request.decision.value)
        return {Fold::excluded, Exclusion::immature};
    const auto t = row.request.decision.value;
    if (t < c.validation_begin.value)
        return row.mature_at.value < c.validation_begin.value
                   ? Membership{Fold::train, Exclusion::none}
                   : Membership{Fold::excluded, Exclusion::purged};
    if (t < c.test_begin.value) {
        if (t - c.validation_begin.value < c.embargo.value)
            return {Fold::excluded, Exclusion::embargo};
        return row.mature_at.value < c.test_begin.value
                   ? Membership{Fold::validation, Exclusion::none}
                   : Membership{Fold::excluded, Exclusion::purged};
    }
    if (t >= c.test_end.value)
        return {Fold::excluded, Exclusion::outside};
    if (t - c.test_begin.value < c.embargo.value)
        return {Fold::excluded, Exclusion::embargo};
    return row.mature_at.value < c.test_end.value ? Membership{Fold::test, Exclusion::none}
                                                  : Membership{Fold::excluded, Exclusion::purged};
}
Result<Normalizer> fit_normalizer(std::span<const LabelRow> rows, const SplitConfig& c) noexcept {
    return fit_normalizer(rows, c, {});
}
Result<Normalizer> fit_normalizer(std::span<const LabelRow> rows, const SplitConfig& c,
                                  Checkpoint checkpoint) {
    checkpoint();
    if (!valid_split(c))
        return {};
    Normalizer out{};
    std::array<long double, feature_count> mean{}, m2{};
    std::size_t progress{};
    for (const auto& row : rows) {
        if ((progress++ & 255U) == 0)
            checkpoint();
        if (membership(row, c).fold != Fold::train)
            continue;
        const auto vector = feature_vector(row.request.features);
        if (!vector)
            return {{}, vector.status};
        ++out.count;
        for (std::size_t j = 0; j < feature_count; ++j) {
            const long double delta = vector.value[j] - mean[j];
            mean[j] += delta / out.count;
            m2[j] += delta * (vector.value[j] - mean[j]);
        }
        out.training_until.value = std::max(out.training_until.value, row.mature_at.value);
    }
    if (out.count < 2)
        return {{}, Status::unavailable};
    for (std::size_t j = 0; j < feature_count; ++j) {
        out.mean[j] = static_cast<double>(mean[j]);
        out.scale[j] = m2[j] > 0 ? static_cast<double>(std::sqrt(m2[j] / out.count)) : 1.0;
        if (!std::isfinite(out.mean[j]) || !std::isfinite(out.scale[j]) || out.scale[j] <= 0)
            return {{}, Status::overflow};
    }
    checkpoint();
    out.fitted_before = c.validation_begin;
    out.status = Status::ok;
    return {out, Status::ok};
}
Result<FeatureVector> normalize(const FeatureState& f, const Normalizer& n) noexcept {
    if (n.version != 1 || n.status != Status::ok || n.count < 2 ||
        n.training_until.value >= n.fitted_before.value)
        return {};
    auto x = feature_vector(f);
    if (!x)
        return x;
    for (std::size_t j = 0; j < feature_count; ++j) {
        if (!std::isfinite(n.mean[j]) || !std::isfinite(n.scale[j]) || n.scale[j] <= 0)
            return {};
        x.value[j] = (x.value[j] - n.mean[j]) / n.scale[j];
        if (!std::isfinite(x.value[j]))
            return {{}, Status::overflow};
    }
    return x;
}
} // namespace research::data
