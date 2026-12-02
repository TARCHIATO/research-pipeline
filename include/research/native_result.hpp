#pragma once
#include "research/native_actor_journal.hpp"
#include "research/native_campaign.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <type_traits>
namespace research::native_execution {
using Digest = provenance::Digest;
using Case = native_campaign::Case;
namespace detail {
struct Wire final {
    std::string bytes;
    std::string_view input;
    std::size_t at{};
    bool reading{};
    explicit Wire(std::string_view b = {}) : input(b), reading(!b.empty()) {}
    std::uint64_t number(std::uint64_t v) {
        if (reading) {
            if (at + 8 > input.size())
                throw std::invalid_argument("execution064 economy size");
            v = 0;
            for (unsigned i = 0; i < 8; ++i)
                v |= static_cast<std::uint64_t>(static_cast<unsigned char>(input[at++])) << (8 * i);
        } else
            for (unsigned i = 0; i < 8; ++i)
                bytes.push_back(static_cast<char>((v >> (8 * i)) & 255U));
        return v;
    }
    template <class T> void scalar(T& v) {
        if constexpr (std::is_same_v<T, bool>) {
            auto x = number(v ? 1 : 0);
            if (x > 1)
                throw std::invalid_argument("execution064 bool");
            v = x != 0;
        } else if constexpr (std::is_same_v<T, double>) {
            v = std::bit_cast<double>(number(std::bit_cast<std::uint64_t>(v)));
            if (!std::isfinite(v))
                throw std::invalid_argument("execution064 finite");
        } else
            v = static_cast<T>(number(static_cast<std::uint64_t>(v)));
    }
};
inline void funding(Wire& h, native_financing::State& s) {
    h.scalar(s.through.value);
    h.scalar(s.posted_through.value);
    h.scalar(s.next_due.value);
    h.scalar(s.rounded[0].value);
    h.scalar(s.rounded[1].value);
    h.scalar(s.rounded[2].value);
    h.scalar(s.posted[0].value);
    h.scalar(s.posted[1].value);
    h.scalar(s.posted[2].value);
    h.scalar(s.unposted[0].value);
    h.scalar(s.unposted[1].value);
    h.scalar(s.unposted[2].value);
    h.scalar(s.postings);
    h.scalar(s.periods);
    h.scalar(s.pending);
}
inline void view(Wire& h, native_actor::View& s) {
    h.scalar(s.fault);
    h.scalar(s.finished);
    h.scalar(s.censored);
    h.scalar(s.quotes);
    h.scalar(s.submits);
    h.scalar(s.settlements);
    h.scalar(s.filled);
    h.scalar(s.source_inputs);
    h.scalar(s.events);
    h.scalar(s.risk_version);
    h.scalar(s.cancel_requests);
    h.scalar(s.declined);
    h.scalar(s.model_unavailable);
    h.scalar(s.digest);
    h.scalar(s.position.value);
    h.scalar(s.pending_buy.value);
    h.scalar(s.pending_sell.value);
    h.scalar(s.cash.value);
    h.scalar(s.fees.value);
    h.scalar(s.closeout_started);
    h.scalar(s.liquidation_submits);
    h.scalar(s.liquidation_settlements);
    h.scalar(s.closeout_entry.value);
    h.scalar(s.financing.value);
    h.scalar(s.debit_interest.value);
    h.scalar(s.credit_interest.value);
    h.scalar(s.stock_borrow.value);
    h.scalar(s.cash_postings);
    funding(h, s.funding);
}
inline void summary(Wire& h, native_evaluator::Summary& s) {
    h.scalar(s.status);
    h.scalar(s.finished);
    h.scalar(s.censored);
    h.scalar(s.hard_fault);
    h.scalar(s.return_defined);
    h.scalar(s.initial_defined);
    h.scalar(s.final_defined);
    h.scalar(s.exposure_defined);
    h.scalar(s.events);
    h.scalar(s.samples);
    h.scalar(s.quotes);
    h.scalar(s.rejected_events);
    h.scalar(s.observed_end.value);
    h.scalar(s.observed.value);
    h.scalar(s.score_observed.value);
    h.scalar(s.score_fresh.value);
    h.scalar(s.fresh.value);
    h.scalar(s.assessed.value);
    h.scalar(s.increase.value);
    h.scalar(s.reduce.value);
    h.scalar(s.capital_breach.value);
    h.scalar(s.risk_breach.value);
    h.scalar(s.asset_time.lo);
    h.scalar(s.asset_time.hi);
    h.scalar(s.committed_time.lo);
    h.scalar(s.committed_time.hi);
    h.scalar(s.notional_time.lo);
    h.scalar(s.notional_time.hi);
    h.scalar(s.score_asset_time.lo);
    h.scalar(s.score_asset_time.hi);
    h.scalar(s.score_committed_time.lo);
    h.scalar(s.score_committed_time.hi);
    h.scalar(s.score_notional_time.lo);
    h.scalar(s.score_notional_time.hi);
    h.scalar(s.initial_equity.value);
    h.scalar(s.final_equity.value);
    h.scalar(s.pnl.value);
    h.scalar(s.peak.value);
    h.scalar(s.max_drawdown.value);
    h.scalar(s.exit_reserve.value);
    h.scalar(s.unposted_expense.value);
    h.scalar(s.cash.value);
    h.scalar(s.fees.value);
    h.scalar(s.financing.value);
    h.scalar(s.position.value);
    h.scalar(s.pending_buy.value);
    h.scalar(s.pending_sell.value);
    h.scalar(s.max_relative_drawdown);
    h.scalar(s.simple_return);
    h.scalar(s.average_score_inventory);
}
inline std::string economy(native_actor::View v, native_evaluator::Summary s) {
    Wire h;
    std::uint64_t tag = 0x46494e414c303538ULL;
    h.scalar(tag);
    view(h, v);
    summary(h, s);
    return h.bytes;
}
inline void economy(std::string_view b, native_actor::View& v, native_evaluator::Summary& s) {
    Wire h(b);
    std::uint64_t tag{};
    h.scalar(tag);
    if (tag != 0x46494e414c303538ULL)
        throw std::invalid_argument("execution064 economy tag");
    view(h, v);
    summary(h, s);
    if (h.at != b.size() || economy(v, s) != b)
        throw std::invalid_argument("execution064 economy canonical");
}
inline void put(std::string& b, std::uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 255U));
}
inline std::uint64_t get(std::string_view b, std::size_t& at, unsigned n) {
    if (at + n > b.size())
        throw std::invalid_argument("execution064 truncated");
    std::uint64_t v{};
    for (unsigned i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[at++])) << (8 * i);
    return v;
}
inline void hash(std::string& b, Digest d) {
    b.append(reinterpret_cast<const char*>(d.data()), 32);
}
inline Digest hash(std::string_view b, std::size_t& at) {
    Digest d{};
    for (auto& v : d)
        v = static_cast<std::uint8_t>(get(b, at, 1));
    return d;
}
} // namespace detail
struct Proof final {
    Case id{};
    Time epoch{};
    std::uint64_t quotes{}, covered_ns{};
    Digest external{}, source{}, build{}, dataset{}, models{}, fit{}, model{}, config{},
        financing{}, evaluation{}, quote_hash{}, final{}, coverage{};
};
struct View final {
    Proof proof;
    std::string_view source_config, finance_config, eval_config, model, economy;
    native_actor::View actor{};
    native_evaluator::Summary summary{};
};
inline native_design::CaseMetric metric(const View& v) {
    const auto& s = v.summary;
    return {v.proof.id.family,
            v.proof.id.ordinal,
            s.simple_return,
            s.max_relative_drawdown,
            s.average_score_inventory,
            s.observed.value,
            s.fresh.value,
            s.score_observed.value,
            v.proof.covered_ns,
            s.capital_breach.value,
            s.risk_breach.value,
            s.return_defined,
            s.censored || !s.exposure_defined,
            s.hard_fault || s.status != Status::ok || v.actor.fault != Status::ok};
}
inline std::string encode_result(const View& v) {
    const auto& p = v.proof;
    std::string b = "RPEX064\n";
    detail::put(b, 1, 4);
    detail::put(b, static_cast<unsigned>(p.id.cohort), 1);
    for (auto n : {p.id.family, p.id.ordinal, p.id.candidate})
        detail::put(b, n, 4);
    for (auto n : {p.epoch.value, p.quotes, p.covered_ns})
        detail::put(b, n, 8);
    for (auto h : {p.external, p.source, p.build, p.dataset, p.models, p.fit, p.model, p.config,
                   p.financing, p.evaluation, p.quote_hash, p.final, p.coverage})
        detail::hash(b, h);
    for (auto a : {v.source_config, v.finance_config, v.eval_config, v.model, v.economy})
        detail::put(b, a.size(), 4);
    for (auto a : {v.source_config, v.finance_config, v.eval_config, v.model, v.economy})
        b.append(a);
    detail::hash(b, provenance::sha256(b));
    return b;
}
inline View decode_result(std::string_view b) {
    if (b.size() < 517 || b.size() > 32768 || !b.starts_with("RPEX064\n"))
        throw std::invalid_argument("execution064 envelope");
    View v{};
    auto& p = v.proof;
    std::size_t at = 8;
    if (detail::get(b, at, 4) != 1)
        throw std::invalid_argument("execution064 schema");
    p.id.cohort = static_cast<native_design::Cohort>(detail::get(b, at, 1));
    p.id.family = static_cast<std::uint32_t>(detail::get(b, at, 4));
    p.id.ordinal = static_cast<std::uint32_t>(detail::get(b, at, 4));
    p.id.candidate = static_cast<std::uint32_t>(detail::get(b, at, 4));
    p.epoch = {detail::get(b, at, 8)};
    p.quotes = detail::get(b, at, 8);
    p.covered_ns = detail::get(b, at, 8);
    for (auto* h : {&p.external, &p.source, &p.build, &p.dataset, &p.models, &p.fit, &p.model,
                    &p.config, &p.financing, &p.evaluation, &p.quote_hash, &p.final, &p.coverage})
        *h = detail::hash(b, at);
    std::array<std::size_t, 5> sizes{};
    std::size_t total{};
    for (auto& n : sizes) {
        n = static_cast<std::size_t>(detail::get(b, at, 4));
        total += n;
    }
    if (at + total + 32 != b.size() || !native_campaign::valid(p.id) ||
        p.id.cohort == native_design::Cohort::train || p.quotes != native_scenario::total ||
        p.covered_ns > native_design::score_ns)
        throw std::invalid_argument("execution064 fields");
    unsigned i{};
    for (auto* a : {&v.source_config, &v.finance_config, &v.eval_config, &v.model, &v.economy}) {
        *a = b.substr(at, sizes[i]);
        at += sizes[i++];
    }
    detail::economy(v.economy, v.actor, v.summary);
    const auto epoch = native_design::epoch(p.id.cohort, p.id.family, p.id.ordinal);
    if (!epoch || epoch.value != p.epoch || provenance::sha256(v.source_config) != p.config ||
        provenance::sha256(v.finance_config) != p.financing ||
        provenance::sha256(v.eval_config) != p.evaluation ||
        provenance::sha256(v.economy) != p.final ||
        p.final != native_actor_journal::final_digest(v.actor, v.summary) ||
        v.actor.quotes != p.quotes || v.summary.quotes != p.quotes || !v.actor.finished ||
        !v.summary.finished)
        throw std::invalid_argument("execution064 result binding");
    native_forecast::Config model{};
    const auto candidate = native_design::candidates()[p.id.candidate - 1];
    if (candidate.policy == native_design::Policy::learned) {
        if (v.model.empty() || v.model.size() > model.model.size() ||
            provenance::sha256(v.model) != p.model)
            throw std::invalid_argument("execution064 model hash");
        model.enabled = true;
        model.model_size = static_cast<std::uint16_t>(v.model.size());
        std::copy(v.model.begin(), v.model.end(), model.model.begin());
    } else if (!v.model.empty() || p.model != Digest{} || p.fit != Digest{})
        throw std::invalid_argument("execution064 unexpected model");
    const auto cfg = native_design::actor_config(p.id.candidate, p.epoch, model);
    const auto source = encode_source_config(native_actor::source_profile(cfg));
    const auto finance = native_financing::encode(cfg.financing);
    const auto eval = native_evaluator::encode(native_evaluator::configuration(cfg));
    if (!source || !finance || !eval ||
        v.source_config !=
            std::string_view(reinterpret_cast<const char*>(source.value.bytes.data()),
                             source.value.size) ||
        v.finance_config !=
            std::string_view(reinterpret_cast<const char*>(finance.value.bytes.data()), 33) ||
        v.eval_config !=
            std::string_view(reinterpret_cast<const char*>(eval.value.bytes.data()), 69) ||
        encode_result(v) != b)
        throw std::invalid_argument("execution064 immutable configs");
    return v;
}
class Executor;
class Outcome final {
    std::string bytes_;
    explicit Outcome(std::string b) : bytes_(std::move(b)) {};
    friend class Executor;

  public:
    [[nodiscard]] std::string_view bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] View view() const {
        return decode_result(bytes_);
    }
};
} // namespace research::native_execution
