#include "research/native_edge.hpp"
#include <cmath>
namespace research::native_edge {
namespace ns = native_scenario;
void Collector::Sum::add(double x) noexcept {
    const auto adjusted = x - correction, next = value + adjusted;
    correction = (next - value) - adjusted;
    value = next;
}
Collector::Collector(Time epoch) noexcept : epoch_(epoch) {
    if (epoch.value < 1000000000 ||
        epoch.value > static_cast<std::uint64_t>(INT64_MAX) - ns::total * ns::cadence - 205)
        status_ = Status::invalid;
}
Status Collector::mature(unsigned l, Pending& p, const ns::Quote& q) noexcept {
    if (!p.entered || q.segment != ns::Segment::score)
        return Status::wrong_state;
    if (l == 0)
        ++counts_.mature;
    if (p.known) {
        const auto y =
            (static_cast<double>(q.bid + q.ask) - static_cast<double>(p.entry_bid + p.entry_ask)) *
            .005;
        const auto error = p.prediction.mean - y;
        if (!std::isfinite(error * error))
            return Status::invalid;
        const int sign = p.prediction.mean > 0 ? 1 : p.prediction.mean < 0 ? -1 : 0;
        for (unsigned f = 0; f < 3; ++f) {
            const auto i = l * 3 + f;
            auto& c = counts_.cells[i];
            auto& s = totals_[i];
            ++c.supported;
            s.bias.add(error);
            s.mse.add(error * error);
            s.zero.add(y * y);
            if (sign) {
                const auto gross = sign * y;
                const auto cost =
                    static_cast<double>(p.entry_ask - p.entry_bid + q.ask - q.bid) * .005 +
                    2 * fees[f];
                const auto net = gross - cost;
                if (!std::isfinite(net))
                    return Status::invalid;
                ++c.probes;
                c.wins += net > 0;
                s.signed_mid.add(gross);
                s.cost.add(cost);
                s.net.add(net);
                if (p.gate[f]) {
                    ++c.gated;
                    c.gated_wins += net > 0;
                    s.gated.add(net);
                }
            }
        }
    }
    p.active = false;
    return Status::ok;
}
Status Collector::observe(const ns::Quote& q, const Prediction* p) noexcept {
    if (status_ != Status::ok)
        return status_;
    auto fail = [&](Status s) {
        status_ = s;
        return s;
    };
    if (!ns::valid(q) || q.tick != next_ ||
        q.event.value != epoch_.value + static_cast<std::uint64_t>(next_) * ns::cadence)
        return fail(Status::gap);
    if (p && (q.segment != ns::Segment::score || p->at != q.available || !std::isfinite(p->mean) ||
              std::abs(p->mean) > 1000 || !std::isfinite(p->variance) || p->variance < 0 ||
              p->variance > 1e6 || !std::isfinite(p->ambiguity) || p->ambiguity < 0 ||
              p->ambiguity > 1000))
        return fail(Status::invalid);
    for (unsigned l = 0; l < 3; ++l) {
        const auto lag = latencies[l], exit = lag + horizon;
        if (q.tick >= exit) {
            auto& old = pending_[l][(q.tick - exit) % 1251];
            if (old.active && old.tick == q.tick - exit) {
                const auto s = mature(l, old, q);
                if (s != Status::ok)
                    return fail(s);
            }
        }
        if (lag && q.tick >= lag) {
            auto& old = pending_[l][(q.tick - lag) % 1251];
            if (old.active && old.tick == q.tick - lag) {
                old.entry_bid = q.bid;
                old.entry_ask = q.ask;
                old.entered = true;
            }
        }
    }
    if (q.segment == ns::Segment::score) {
        ++counts_.requested;
        counts_.available += p != nullptr;
        if (q.tick - ns::warmup < common) {
            counts_.common_available += p != nullptr;
            for (unsigned l = 0; l < 3; ++l) {
                auto& slot = pending_[l][q.tick % 1251];
                if (slot.active)
                    return fail(Status::capacity);
                slot = {};
                slot.active = true;
                slot.tick = q.tick;
                slot.known = p != nullptr;
                if (p) {
                    slot.prediction = *p;
                    for (unsigned f = 0; f < 3; ++f)
                        slot.gate[f] =
                            std::abs(p->mean) > static_cast<double>(q.ask - q.bid) * .01 +
                                                    2 * fees[f] + p->ambiguity + .05 * p->variance;
                }
                if (latencies[l] == 0) {
                    slot.entry_bid = q.bid;
                    slot.entry_ask = q.ask;
                    slot.entered = true;
                }
            }
        } else
            ++counts_.excluded;
    }
    ++next_;
    return Status::ok;
}
Metrics Collector::finish() const noexcept {
    auto out = counts_;
    out.status = status_;
    out.quotes = next_;
    if (out.status == Status::ok && (next_ != ns::total || out.requested != ns::score ||
                                     out.mature != common || out.excluded != 1250))
        out.status = Status::gap;
    for (const auto& ring : pending_)
        for (const auto& p : ring)
            if (p.active && out.status == Status::ok)
                out.status = Status::gap;
    for (unsigned i = 0; i < 9; ++i) {
        auto& c = out.cells[i];
        const auto& s = totals_[i];
        if (c.supported != out.common_available && out.status == Status::ok)
            out.status = Status::gap;
        if (c.supported) {
            const auto n = static_cast<double>(c.supported);
            c.bias = s.bias.value / n;
            c.mse = s.mse.value / n;
            c.zero_mse = s.zero.value / n;
        }
        if (c.probes) {
            const auto n = static_cast<double>(c.probes);
            c.signed_mid = s.signed_mid.value / n;
            c.quoted_cost = s.cost.value / n;
            c.net = s.net.value / n;
        }
        if (c.gated)
            c.gated_net = s.gated.value / static_cast<double>(c.gated);
        for (auto x : {c.bias, c.mse, c.zero_mse, c.signed_mid, c.quoted_cost, c.net, c.gated_net})
            if (!std::isfinite(x))
                out.status = Status::invalid;
        c.defined = out.status == Status::ok && c.supported > 0;
        c.probe_defined = out.status == Status::ok && c.probes > 0;
        c.gate_defined = out.status == Status::ok && c.gated > 0;
    }
    // A later cell may reveal a global failure; no earlier cell remains marked defined.
    if (out.status != Status::ok)
        for (auto& c : out.cells)
            c.defined = c.probe_defined = c.gate_defined = false;
    return out;
}
} // namespace research::native_edge
