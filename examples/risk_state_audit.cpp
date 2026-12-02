#include "../scenarios/state_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
namespace {
std::atomic<std::uint64_t> allocations{0};
std::atomic<bool> counting{false};
void count() noexcept {
    if (counting.load(std::memory_order_relaxed))
        allocations.fetch_add(1, std::memory_order_relaxed);
}
void* allocate(std::size_t n) {
    count();
    if (void* p = std::malloc(n == 0 ? 1 : n))
        return p;
    throw std::bad_alloc();
}
void* aligned_allocate(std::size_t n, std::size_t alignment) {
    count();
    void* out = nullptr;
    if (posix_memalign(&out, alignment, n == 0 ? 1 : n) != 0)
        throw std::bad_alloc();
    return out;
}
} // namespace
void* operator new(std::size_t n) {
    return allocate(n);
}
void* operator new[](std::size_t n) {
    return allocate(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}
void* operator new(std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void* operator new[](std::size_t n, std::align_val_t a) {
    return aligned_allocate(n, static_cast<std::size_t>(a));
}
void operator delete(void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept {
    std::free(p);
}
namespace {
using namespace research;
using namespace research::qualification;
namespace rs = research::risk_state;
struct Output {
    std::filesystem::path path;
    std::ofstream state, checks, budgets;
    unsigned count{};
    explicit Output(const std::filesystem::path& p)
        : path(p), state(p / "state.csv"), checks(p / "checks.csv"),
          budgets(p / "budgets.bin", std::ios::binary) {
        for (auto* f : {&state, &checks, &budgets})
            f->exceptions(std::ios::badbit | std::ios::failbit);
        state << "case,schema,status,model_status,fault,cost_status,decision_status,sequence,"
                 "digest,time,supported,market_known,model_available,accepted_model,paced,native_"
                 "required,cash,position,fees,financing,pending_buy,pending_sell,buy_cash,sell_"
                 "cash,buy_fees,sell_fees,buy_price,sell_price,buy_fee,sell_fee,bid,ask,quote_"
                 "sequence,quote_available,model_available_at,basis_available,sigma,stress_move,"
                 "exit_cost,volume,publisher,publication_version,input_source,input_version,budget_"
                 "id,budget_version,model_until,model_deadline,decision_until,decision_deadline,"
                 "quote_age,quote_age_defined,model_age,model_age_defined,basis_age,basis_age_"
                 "defined,view_status,lower,upper,committed_lower,committed_upper,worst,capital_"
                 "basis,risk_used,stress_used,notional_used,capacity,child,long_active,short_"
                 "active,breached,quota,quota_remaining,constraint_child,plan_status,target,"
                 "runtime_delta,tracked_child,permission_state,permission_reason,may_increase,may_"
                 "reduce,safety_causes,capital_status,capital_breached,capital_minimum,initial_gap,"
                 "maintenance_gap,equity_status,equity,equity_fresh,drawdown_peak,drawdown_limit,"
                 "drawdown_latched,pace_status,pace_available,credit_lo,credit_hi,pace_rate,pace_"
                 "horizon,pace_until,pace_next_status,pace_next,native_status,native_remaining,"
                 "native_id,next_native_grant,native_grant_overflow,unresolved,unconfirmed,"
                 "incidents,last_event_defined,last_event_status,last_action_status\n";
        checks << "case,side,quantity,status,constraint_only,admission_status,reducing,frozen_"
                  "reference,broker_before_status,broker_after_status,broker_before_short_gap,"
                  "broker_after_short_gap\n";
    }
    void write(unsigned id, const SessionEngine& core) {
        const auto seq = core.sequence(), digest = core.digest();
        const auto s = core.risk_state();
        if (seq != core.sequence() || digest != core.digest())
            throw std::runtime_error("snapshot mutation");
        const auto& a = s.account;
        const auto& v = s.view;
        const auto& r = v.risk;
        state << id << ',' << s.version << ',' << static_cast<unsigned>(s.status) << ','
              << static_cast<unsigned>(s.model_status) << ',' << static_cast<unsigned>(s.fault)
              << ',' << static_cast<unsigned>(s.cost_status) << ','
              << static_cast<unsigned>(s.decision_status) << ',' << s.sequence << ',' << s.digest
              << ',' << s.asof.value << ',' << s.supported << ',' << s.market_known << ','
              << s.model_available << ',' << s.accepted_model_present << ',' << s.pacing_enabled
              << ',' << s.native_required << ',' << a.cash.value << ',' << a.position.value << ','
              << a.fees.value << ',' << a.financing.value << ',' << a.pending_buy.value << ','
              << a.pending_sell.value << ',' << a.pending_buy_cash.value << ','
              << a.pending_sell_cash.value << ',' << a.pending_buy_fees.value << ','
              << a.pending_sell_fees.value << ',' << a.buy_price_ceiling.value << ','
              << a.sell_price_floor.value << ',' << a.buy_fee_ceiling.value << ','
              << a.sell_fee_ceiling.value << ',' << s.market.bid.value << ',' << s.market.ask.value
              << ',' << s.market.stamp.sequence << ',' << s.market.stamp.available.value << ','
              << s.inputs.available.value << ',' << s.inputs.basis.available.value << ','
              << s.inputs.sigma_h.value << ',' << s.inputs.stress_move.value << ','
              << s.inputs.liquidation_cost.value << ',' << s.inputs.market_volume.value << ','
              << s.publisher << ',' << s.publication_version << ',' << s.inputs.source << ','
              << s.inputs.version << ',' << s.declared.id << ',' << s.declared.version << ','
              << s.model_until.value << ',' << s.model_deadline_defined << ','
              << s.decision_until.value << ',' << s.decision_deadline_defined << ','
              << s.quote_age.value.value << ',' << s.quote_age.defined << ','
              << s.model_age.value.value << ',' << s.model_age.defined << ','
              << s.basis_age.value.value << ',' << s.basis_age.defined << ','
              << static_cast<unsigned>(v.status) << ',' << v.lower.value << ',' << v.upper.value
              << ',' << r.committed_lower.value << ',' << r.committed_upper.value << ','
              << r.worst_absolute.value << ',' << r.capital_basis.value << ',' << r.risk_used.value
              << ',' << r.stress_used.value << ',' << r.notional_used.value << ','
              << r.liquidation_capacity.value << ',' << v.child.value << ',' << r.long_active << ','
              << r.short_active << ',' << v.breached << ',' << s.quota_used.value << ','
              << s.quota_remaining.value << ',' << s.constraint_child.value << ','
              << static_cast<unsigned>(s.plan.status) << ',' << s.plan.target.value << ','
              << s.runtime_delta.value << ',' << s.plan.suggested.value << ','
              << static_cast<unsigned>(s.safety.permission.state) << ','
              << static_cast<unsigned>(s.safety.permission.reason) << ','
              << s.safety.permission.may_increase << ',' << s.safety.permission.may_reduce << ','
              << s.safety.causes << ',' << static_cast<unsigned>(s.capital.status) << ','
              << s.capital.breached << ',' << s.capital.minimum_equity.value << ','
              << s.capital.initial_gap.value << ',' << s.capital.maintenance_gap.value << ','
              << static_cast<unsigned>(s.equity_status) << ',' << s.equity.value << ','
              << s.equity_fresh << ',' << s.drawdown.peak.value << ',' << s.drawdown.limit.value
              << ',' << s.drawdown.breached << ',' << static_cast<unsigned>(s.pacing.status) << ','
              << s.pacing.available.value << ',' << s.pacing.credit_lo << ',' << s.pacing.credit_hi
              << ',' << s.pacing.rate.value << ',' << s.pacing.horizon.value << ','
              << s.pacing.valid_until.value << ',' << static_cast<unsigned>(s.pacing.next_status)
              << ',' << s.pacing.next_unit.value << ',' << static_cast<unsigned>(s.native.status)
              << ',' << s.native_remaining.value << ',' << s.native.id << ','
              << s.next_native_grant.value << ',' << s.native_grant_overflow << ','
              << s.unresolved_cancels << ',' << s.unconfirmed_orders << ',' << s.incidents << ','
              << s.last_event_defined << ',' << static_cast<unsigned>(s.last_event_status) << ','
              << static_cast<unsigned>(s.last_action_status) << '\n';
        for (const auto* budget : {&s.declared, &s.effective.budget}) {
            const auto bytes = risk_budget::encode(*budget);
            if (!bytes)
                throw std::runtime_error("budget encoding");
            budgets.write(reinterpret_cast<const char*>(bytes.value.data()),
                          static_cast<std::streamsize>(bytes.value.size()));
        }
        for (auto side : {Side::buy, Side::sell})
            for (auto q : {1, 2, 3}) {
                const auto c = rs::check_constraints(s, side, {q});
                checks << id << ',' << static_cast<unsigned>(side) << ',' << q << ','
                       << static_cast<unsigned>(c.status) << ',' << c.constraint_only << ','
                       << static_cast<unsigned>(c.admission.status) << ',' << c.admission.reducing
                       << ',' << c.admission.frozen_reference << ','
                       << static_cast<unsigned>(c.broker_before.status) << ','
                       << static_cast<unsigned>(c.broker_after.status) << ','
                       << c.broker_before.short_gap.value << ',' << c.broker_after.short_gap.value
                       << '\n';
            }
        ++count;
    }
    void meta(std::string_view kind) {
        state.flush();
        checks.flush();
        budgets.flush();
        std::ofstream m(path / "metadata.json");
        m << "{\"source_hash\":\"" << source_hash << "\",\"schema\":1,\"kind\":\"" << kind
          << "\",\"states\":" << count << ",\"checks\":" << count * 6
          << ",\"account_authority\":\"existing_Ledger\",\"new_order_authorization\":false,"
             "\"market_qualification\":false}\n";
    }
};
void new_dir(const std::filesystem::path& p) {
    if (!std::filesystem::create_directory(p))
        throw std::runtime_error("new directory required");
}
void oracle(const std::filesystem::path& p) {
    new_dir(p);
    Output out(p);
    std::ofstream profiles(p / "profiles.csv");
    profiles << "case,position,paced,sigma,volume,pending,offset\n";
    for_each_state([&](unsigned id, std::int64_t q, bool paced, std::int64_t sigma,
                       std::int64_t volume, bool pending, std::uint64_t offset) {
        RiskDriver d(state_config(paced));
        state_seed(d, q, pending);
        state_update(d, sigma, volume);
        if (offset) {
            d.time += offset - 1;
            d.fact(EventKind::timer, 0);
        }
        profiles << id << ',' << q << ',' << paced << ',' << sigma << ',' << volume << ','
                 << pending << ',' << offset << '\n';
        out.write(id, d.core());
    });
    out.meta("public_grid");
}
void event_row(std::ostream& out, const Event& e, const EventOutcome& o) {
    const auto wire = encode_event(e);
    if (!wire)
        throw std::runtime_error("wire");
    out << e.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value << ','
        << static_cast<unsigned>(o.status) << ',';
    constexpr char digits[] = "0123456789abcdef";
    for (auto b : wire.value.view()) {
        const auto n = std::to_integer<unsigned>(b);
        out << digits[n >> 4] << digits[n & 15];
    }
    out << '\n';
}
void trace(const std::filesystem::path& p) {
    new_dir(p);
    Output out(p);
    std::ofstream events(p / "events.csv");
    events << "sequence,kind,time,status,wire\n";
    RiskDriver d(paced_config(), p / "account.journal");
    liquidation_cycle(d, [&](const Event& e, const EventOutcome& o, const SessionEngine& core) {
        out.write(static_cast<unsigned>(e.sequence), core);
        event_row(events, e, o);
    });
    out.meta("recorded_account");
}
void replay(const std::filesystem::path& file, const std::filesystem::path& p) {
    new_dir(p);
    Output out(p);
    std::ofstream events(p / "events.csv");
    events << "sequence,kind,time,status,wire\n";
    const auto journal = DurableSession::open(file);
    auto core = std::make_unique<SessionEngine>(journal->engine().config());
    std::uint64_t cursor{};
    for (;;) {
        const auto e = journal->read_event(cursor);
        if (e.status == Status::unavailable)
            break;
        if (!e)
            throw std::runtime_error("read");
        const auto o = core->apply(e.value);
        out.write(static_cast<unsigned>(e.value.sequence), *core);
        event_row(events, e.value, o);
    }
    if (core->digest() != journal->engine().digest())
        throw std::runtime_error("replay digest");
    out.meta("recorded_account");
}
void benchmark() {
    RiskDriver d(state_config(false));
    state_seed(d, 1, false);
    const auto snapshot = d.core().risk_state();
    constexpr unsigned n = 65536;
    std::uint64_t checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto s = d.core().risk_state();
        checksum += static_cast<std::uint64_t>(s.view.risk.worst_absolute.value) + s.version;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < n; ++i) {
        const auto c = rs::check_constraints(snapshot, Side::buy, {1});
        checksum += static_cast<unsigned>(c.status) + static_cast<unsigned>(c.constraint_only);
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"queries\":" << n << ",\"checks\":" << n << ",\"mean_query_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / n
              << ",\"mean_check_ns\":"
              << std::chrono::duration<double, std::nano>(end - middle).count() / n
              << ",\"state_bytes\":" << sizeof(rs::State)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "oracle")
            oracle(argv[2]);
        else if (argc == 3 && std::string_view(argv[1]) == "trace")
            trace(argv[2]);
        else if (argc == 4 && std::string_view(argv[1]) == "replay")
            replay(argv[2], argv[3]);
        else if (argc == 2 && std::string_view(argv[1]) == "benchmark")
            benchmark();
        else
            throw std::runtime_error(
                "oracle NEW_DIR | trace NEW_DIR | replay JOURNAL NEW_DIR | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
