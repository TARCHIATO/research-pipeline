#include "../scenarios/state_fixture.hpp"
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace rs = research::risk_state;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void contract() {
    auto old = std::make_unique<SessionEngine>(PipelineConfig{});
    const auto a = old->risk_state();
    CHECK(a.version == 1 && !a.supported && a.status == Status::unsupported &&
          (a.incidents & rs::unsupported));
    CHECK(a.account.cash == old->account().cash);
    CHECK(rs::check_constraints(a, Side::buy, {1}).status == Status::unsupported);
    RiskDriver d(state_config());
    auto s = d.core().risk_state();
    CHECK(s.supported && s.status == Status::unavailable && !s.market_known && !s.model_available &&
          !s.quote_age.defined && !s.last_event_defined);
    state_seed(d, 0, false);
    s = d.core().risk_state();
    CHECK(s.version == 1 && s.status == Status::ok && s.accepted_model_present &&
          s.model_available && s.quote_age.defined && s.model_age.defined && s.basis_age.defined);
    CHECK(s.publication_version == 1 && s.publisher == 30 && s.inputs.source == 28 &&
          s.costs.source == 900 && s.declared.id == 1 && s.declared.version == 1);
}
void merge() {
    auto c = state_config();
    c.capital.max_short = {3};
    c.capital.price_stress_ppm = 20000;
    c.capital.initial_margin_ppm = 1500000;
    c.capital.maintenance_margin_ppm = 1200000;
    c.capital.max_cash_debt = {0};
    RiskDriver d(c);
    state_seed(d, 0, false);
    const auto s = d.core().risk_state();
    CHECK(s.declared.max_short.value == 8 && s.effective.budget.max_short.value == 3);
    CHECK(s.effective.budget.capital_stress_ppm == 20000 &&
          s.effective.budget.initial_margin_ppm == 1500000 &&
          s.effective.budget.maintenance_margin_ppm == 1200000);
    CHECK(s.broker_config.max_short.value == 3 &&
          s.effective.budget.risk_money == s.declared.risk_money);
    CHECK(s.capital_convention == rs::CapitalConvention::pending_fill_corners_stressed_equity &&
          s.risk_convention == rs::RiskConvention::worst_pending_absolute_move_over_horizon);
}
void deadlines() {
    RiskDriver d(state_config());
    state_seed(d, 0, false);
    auto s = d.core().risk_state();
    CHECK(s.model_until.value == d.quote.stamp.available.value + 20 && s.model_deadline_defined &&
          s.decision_deadline_defined);
    const auto until = s.model_until;
    d.time = until.value - 1;
    d.fact(EventKind::timer, 0);
    s = d.core().risk_state();
    CHECK(s.asof == until && s.model_status == Status::ok);
    d.fact(EventKind::timer, 0);
    s = d.core().risk_state();
    CHECK(s.model_status == Status::stale && (s.incidents & rs::unusable_model) &&
          !s.safety.permission.may_reduce);
    RiskDriver bad(state_config());
    state_seed(bad, 0, false);
    const auto prior = bad.core().risk_state();
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(bad.config, bad.quote, 1, {bad.time + 2});
    bad.emit(e, Status::future);
    s = bad.core().risk_state();
    CHECK(!s.model_available && s.accepted_model_present && s.publication_version == 1 &&
          s.inputs == prior.inputs && s.model_until == prior.model_until);
}
void incidents() {
    RiskDriver d(state_config());
    state_seed(d, 2, true);
    state_update(d, 4000000, 0);
    const auto s = d.core().risk_state();
    CHECK(s.model_status == Status::ok && (s.incidents & rs::constraint_breach) &&
          (s.incidents & rs::no_capacity) && (s.incidents & rs::retained_quota_full));
    CHECK((s.incidents & rs::pacing_empty) && (s.incidents & rs::increase_blocked) &&
          s.quota_used.value == 3 && s.unresolved_cancels > 0);
    CHECK(s.view.risk.committed_upper.value == 2 && s.view.risk.committed_lower.value == 1 &&
          s.account.pending_sell.value == 1);
    RiskDriver fault(state_config());
    state_seed(fault, 0, false);
    Event e{};
    e.kind = EventKind::fill;
    e.fill = {1, 99, {1, 1, 1}, {1}, {100000010}, {100}, {fault.time + 1}, {fault.time + 1}};
    fault.emit(e, Status::unknown_order);
    const auto broken = fault.core().risk_state();
    CHECK(broken.model_status == Status::ok && broken.fault == Status::unknown_order &&
          broken.status == Status::unknown_order && (broken.incidents & rs::account_fault) &&
          (broken.incidents & rs::last_event_issue));
    CHECK(rs::check_constraints(broken, Side::buy, {1}).status == Status::unknown_order);
}
void children() {
    RiskDriver d(state_config());
    state_seed(d, 0, false);
    auto s = d.core().risk_state();
    const auto ok = rs::check_constraints(s, Side::buy, {1});
    CHECK(ok.status == Status::ok && ok.constraint_only && !ok.admission.reducing);
    CHECK(rs::check_constraints(s, Side::buy, {2}).status == Status::infeasible);
    CHECK(rs::check_constraints(s, Side::buy, {0}).status == Status::invalid);
    d.submit(1, 1);
    s = d.core().risk_state();
    CHECK(s.pacing.available.value == 0 &&
          rs::check_constraints(s, Side::buy, {1}).status == Status::infeasible);
    auto unsupported = s;
    unsupported.version = 2;
    CHECK(rs::check_constraints(unsupported, Side::buy, {1}).status == Status::unsupported);
}
void financial() {
    for (auto sign : {-1, 1}) {
        RiskDriver d(state_config(false));
        state_seed(d, sign, false);
        const auto s = d.core().risk_state();
        CHECK(s.equity_status == Status::ok && s.equity.value == 1999999880 && s.equity_fresh);
        CHECK(s.account.fees.value == 100 &&
              s.account.cash.value == 2000000000 - sign * (sign > 0 ? 100000010 : 99999990) - 100);
        CHECK(s.drawdown.peak.value >= s.equity.value &&
              s.equity_convention ==
                  rs::EquityConvention::ledger_bid_ask_without_additional_exit_fees);
    }
    RiskDriver d(state_config(false));
    state_seed(d, -1, false);
    auto s = d.core().risk_state();
    s.broker_config.max_short = {1};
    const auto a = rs::check_constraints(s, Side::sell, {1});
    CHECK(a.status == Status::infeasible);
    CHECK(rs::check_constraints(s, Side::buy, {1}).status == Status::ok);
}
void readonly() {
    RiskDriver d(state_config());
    state_seed(d, 1, true);
    const auto seq = d.core().sequence(), digest = d.core().digest();
    const auto a = d.core().account();
    for (unsigned i = 0; i < 256; ++i) {
        const auto s = d.core().risk_state();
        (void)rs::check_constraints(s, Side::sell, {1});
        CHECK(s.sequence == seq && s.digest == digest && s.account.cash == a.cash &&
              s.account.pending_buy == a.pending_buy && s.quota_used.value == 2);
    }
    CHECK(d.core().sequence() == seq && d.core().digest() == digest &&
          d.core().account().position == a.position);
}
void recovery(const std::filesystem::path& root, const char* executable) {
    const auto dir = root / ("state-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto p = dir / "account.journal";
    std::cout << "journal=" << p.string() << '\n';
    std::uint64_t digest{};
    {
        RiskDriver d(state_config(), p);
        state_seed(d, 2, true);
        state_update(d, 4000000, 10);
        const auto s = d.core().risk_state();
        CHECK(s.account.position.value == 2 && s.account.pending_sell.value == 1 &&
              s.publication_version == 2);
        digest = s.digest;
    }
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(executable, executable, "read", p.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int code{};
    CHECK(waitpid(pid, &code, 0) == pid && WIFEXITED(code) && WEXITSTATUS(code) == 0);
    const auto r = DurableSession::open(p);
    const auto s = r->engine().risk_state();
    CHECK(s.digest == digest && s.view.breached && s.quota_used.value == 3);
}
void matrix() {
    unsigned n{};
    for_each_state([&](unsigned, std::int64_t q, bool paced, std::int64_t sigma,
                       std::int64_t volume, bool pending, std::uint64_t offset) {
        RiskDriver d(state_config(paced));
        state_seed(d, q, pending);
        state_update(d, sigma, volume);
        if (offset) {
            d.time += offset - 1;
            d.fact(EventKind::timer, 0);
        }
        const auto s = d.core().risk_state();
        const auto& o = d.core().last_outcome();
        CHECK(s.sequence == o.sequence && s.digest == o.digest && s.model_status == o.risk_status &&
              s.account.position.value == q && s.runtime_delta == o.suggested_delta);
        CHECK(s.quota_used == o.risk_capacity_used && s.publication_version == o.risk_version &&
              s.safety.permission.may_increase == o.permission.may_increase &&
              s.safety.permission.may_reduce == o.permission.may_reduce);
        if (s.model_status == Status::ok) {
            CHECK(s.view.risk.risk_used.value == s.view.risk.worst_absolute.value * sigma &&
                  s.view.risk.liquidation_capacity.value == volume / 10);
            CHECK(s.constraint_child.value >= 0 && s.constraint_child.value <= s.view.child.value);
        } else
            CHECK(s.constraint_child.value == 0);
        ++n;
    });
    CHECK(n == state_profile_count);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc >= 2 ? argv[1] : "";
        if (g == "contract")
            contract();
        else if (g == "merge")
            merge();
        else if (g == "deadlines")
            deadlines();
        else if (g == "incidents")
            incidents();
        else if (g == "checks")
            children();
        else if (g == "financial")
            financial();
        else if (g == "readonly")
            readonly();
        else if (g == "matrix")
            matrix();
        else if (g == "recovery" && argc == 3)
            recovery(argv[2], argv[0]);
        else if (g == "read" && argc == 3) {
            const auto r = DurableSession::open(argv[2]);
            const auto s = r->engine().risk_state();
            CHECK(s.publication_version == 2 && s.account.position.value == 2 &&
                  s.account.pending_sell.value == 1 && s.view.breached && s.quota_used.value == 3);
        } else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
