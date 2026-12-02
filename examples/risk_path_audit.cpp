#include "../scenarios/path_fixture.hpp"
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
namespace rp = research::risk_path;
void summary(std::ostream& o, std::uint64_t id, unsigned policy, const rp::Summary& s) {
    o << id << ',' << policy << ',' << static_cast<unsigned>(s.status) << ',' << s.orders << ','
      << s.fills << ',' << s.rows << ',' << s.trace_truncated << ',' << s.flat_completed << ','
      << s.asof.value << ',' << s.end.value << ',' << s.flatten_from.value << ',' << s.flat_at.value
      << ',' << s.breach_time.value << ',' << s.scenario_breach_time.value << ','
      << s.unavailable_time.value << ',' << s.exposure_area.lo << ',' << s.exposure_area.hi << ','
      << s.risk_area.lo << ',' << s.risk_area.hi << ',' << s.excess_area.lo << ','
      << s.excess_area.hi << ',' << s.scenario_excess_area.lo << ',' << s.scenario_excess_area.hi
      << ',' << s.position.value << ',' << s.pending_buy.value << ',' << s.pending_sell.value << ','
      << s.turnover.value << ',' << s.cash.value << ',' << s.fees.value << ','
      << s.initial_equity.value << ',' << s.final_equity.value << ',' << s.price_pnl.value << ','
      << s.execution_cost.value << ',' << s.maximum_drawdown.value << '\n';
}
void oracle(const std::filesystem::path& path) {
    if (!std::filesystem::create_directory(path))
        throw std::runtime_error("new directory required");
    std::ofstream profiles(path / "profiles.csv"), nodes(path / "nodes.csv"),
        summaries(path / "summaries.csv"), traces(path / "trace.csv"), orders(path / "orders.csv"),
        fills(path / "fills.csv");
    for (auto* f : {&profiles, &nodes, &summaries, &traces, &orders, &fills})
        f->exceptions(std::ios::badbit | std::ios::failbit);
    profiles << "case,reference,sign,family,latency,delay,drift\n";
    nodes << "case,index,at,bid,ask,quote_sequence,quote_available,model_available,basis_sequence,"
             "basis_available,valid_until,sigma,volume,exit_cost,version,venue_volume\n";
    summaries << "case,policy,status,orders,fills,rows,truncated,flat_completed,asof,end,flatten_"
                 "from,flat_at,breach_time,scenario_breach_time,unavailable_time,exposure_lo,"
                 "exposure_hi,risk_lo,risk_hi,excess_lo,excess_hi,scenario_excess_lo,scenario_"
                 "excess_hi,position,pending_buy,pending_sell,turnover,cash,fees,initial_equity,"
                 "final_equity,price_pnl,execution_cost,mdd\n";
    traces << "case,policy,kind,at,order,position,pending_buy,pending_sell,requested,target,quota,"
              "venue_capacity,cash,fees,equity,execution_cost,price_pnl,mid,model_status,gate_"
              "status,breached,pacing_lo,pacing_hi\n";
    orders << "case,policy,id,side,quantity,sent,filled,state,reserve_price,reserve_fee\n";
    fills << "case,policy,id,order,quantity,price,fees,exchange,available\n";
    auto w = std::make_unique<rp::Workspace>();
    auto trace = std::make_unique<std::array<rp::Row, 512>>();
    std::uint64_t total_orders{}, total_fills{}, total_rows{}, censored{}, unavailable{};
    for_each_path([&](const PathCase& c) {
        profiles << c.id << ',' << c.reference << ',' << c.sign << ',' << c.family << ','
                 << c.latency << ',' << c.model_delay << ',' << c.drift << '\n';
        auto f = std::make_unique<PathFixture>(c);
        for (std::size_t i = 0; i < f->count; ++i) {
            const auto& n = f->nodes[i];
            nodes << c.id << ',' << i << ',' << n.at.value << ',' << n.quote.bid.value << ','
                  << n.quote.ask.value << ',' << n.quote.stamp.sequence << ','
                  << n.quote.stamp.available.value << ',' << n.inputs.available.value << ','
                  << n.inputs.basis.sequence << ',' << n.inputs.basis.available.value << ','
                  << n.inputs.valid_until.value << ',' << n.inputs.sigma_h.value << ','
                  << n.inputs.market_volume.value << ',' << n.inputs.liquidation_cost.value << ','
                  << n.inputs.version << ',' << n.venue_volume.value << '\n';
        }
        for (unsigned p = 0; p < 3; ++p) {
            f->config.policy = static_cast<risk_shock::Policy>(p);
            const auto s = rp::run(f->config, f->seed.input, f->seed.ledger, f->path(), *w, *trace);
            if (s.status != Status::ok || s.trace_truncated)
                throw std::runtime_error("path failed");
            summary(summaries, c.id, p, s);
            for (unsigned i = 0; i < s.rows; ++i) {
                const auto& r = (*trace)[i];
                traces << c.id << ',' << p << ',' << static_cast<unsigned>(r.kind) << ','
                       << r.at.value << ',' << r.order << ',' << r.position.value << ','
                       << r.pending_buy.value << ',' << r.pending_sell.value << ','
                       << r.requested.value << ',' << r.target.value << ',' << r.quota.value << ','
                       << r.venue_capacity.value << ',' << r.cash.value << ',' << r.fees.value
                       << ',' << r.equity.value << ',' << r.execution_cost.value << ','
                       << r.price_pnl.value << ',' << r.mid.value << ','
                       << static_cast<unsigned>(r.model_status) << ','
                       << static_cast<unsigned>(r.gate_status) << ',' << r.breached << ','
                       << r.pacing_lo << ',' << r.pacing_hi << '\n';
            }
            w->ledger.for_each_order([&](std::uint64_t id, const OrderRecord& o) {
                if (id != 1)
                    orders << c.id << ',' << p << ',' << id << ','
                           << static_cast<unsigned>(o.request.side) << ','
                           << o.request.quantity.value << ',' << o.request.sent.value << ','
                           << o.filled.value << ',' << static_cast<unsigned>(o.state) << ','
                           << o.reserve_price.value << ',' << o.reserve_fee.value << '\n';
            });
            for (std::uint64_t id = 2; id < 2 + s.fills; ++id) {
                const auto* record = w->ledger.fill(id);
                if (!record)
                    throw std::runtime_error("missing ledger fill");
                const auto& x = record->current;
                fills << c.id << ',' << p << ',' << id << ',' << x.order_id << ','
                      << x.quantity.value << ',' << x.price.value << ',' << x.fees.value << ','
                      << x.exchange.value << ',' << x.available.value << '\n';
            }

            total_orders += s.orders;
            total_fills += s.fills;
            total_rows += s.rows;
            censored += !s.flat_completed;
            unavailable += s.unavailable_time.value > 0;
        }
    });
    std::ofstream meta(path / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"profiles\":" << path_case_count
         << ",\"runs\":" << path_case_count * 3 << ",\"orders\":" << total_orders
         << ",\"fills\":" << total_fills << ",\"trace_rows\":" << total_rows
         << ",\"censored_runs\":" << censored << ",\"unavailable_runs\":" << unavailable
         << ",\"targets_executed_in_research_ledger\":true,\"native_runtime_integration\":false,"
            "\"public_synthetic\":true,\"heldout_opened\":false,\"market_qualification\":false}\n";
}
void benchmark() {
    auto f = std::make_unique<PathFixture>();
    auto w = std::make_unique<rp::Workspace>();
    (void)rp::run(f->config, f->seed.input, f->seed.ledger, f->path(), *w);
    allocations = 0;
    counting = true;
    constexpr unsigned repeats = 256;
    std::uint64_t checksum{};
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < repeats; ++i) {
        const auto s = rp::run(f->config, f->seed.input, f->seed.ledger, f->path(), *w);
        if (s.status != Status::ok)
            std::abort();
        checksum += s.orders + s.fills + static_cast<std::uint64_t>(s.execution_cost.value);
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"runs\":" << repeats << ",\"mean_path_ns\":"
              << std::chrono::duration<double, std::nano>(end - begin).count() / repeats
              << ",\"workspace_bytes\":" << sizeof(*w)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "oracle")
            oracle(argv[2]);
        else if (argc == 2 && std::string_view(argv[1]) == "benchmark")
            benchmark();
        else
            throw std::runtime_error("usage: risk_path_audit oracle NEW_DIRECTORY | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
