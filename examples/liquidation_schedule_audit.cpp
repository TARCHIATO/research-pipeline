#include "../scenarios/schedule_fixture.hpp"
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
namespace ls = research::liquidation_schedule;
void summary_header(std::ostream& o) {
    o << "case,profile,scenario,projection_status,projection_reason,status,reason,inventory_"
         "defined,inventory,remaining,reserved,children,resolution,first,last,completion,idle,fill_"
         "time,cash,fees,financing,renewal,readmission,worst,completed,trace_rows,truncated\n";
}
void summary(std::ostream& out, std::uint64_t id, unsigned profile, const ls::Projection& p) {
    for (unsigned i = 0; i < 4; ++i) {
        const auto& s = p.scenarios[i];
        out << id << ',' << profile << ',' << i << ',' << static_cast<unsigned>(p.status) << ','
            << static_cast<unsigned>(p.reason) << ',' << static_cast<unsigned>(s.status) << ','
            << static_cast<unsigned>(s.reason) << ',' << s.inventory_defined << ','
            << s.inventory.value << ',' << s.remaining.value << ',' << s.reserved.value << ','
            << s.children << ',' << s.resolution.value << ',' << s.first_submit.value << ','
            << s.last_submit.value << ',' << s.completion.value << ',' << s.idle.value << ','
            << s.fill_time.value << ',' << s.final_cash.value << ',' << s.final_fees.value << ','
            << s.final_financing.value << ',' << s.model_renewal_required << ','
            << s.readmission_required << ',' << p.worst << ',' << p.completed << ',' << p.trace_rows
            << ',' << p.trace_truncated << '\n';
    }
}
void steps_header(std::ostream& o) {
    o << "case,profile,scenario,index,waits,submit,fill,release,before,quantity,after,used_before,"
         "used_after,credit_lo,credit_hi,cash,fees\n";
}
void steps(std::ostream& o, std::uint64_t id, unsigned profile, const ls::Projection& p,
           std::span<const ls::Step> trace) {
    if (p.trace_rows > trace.size())
        throw std::runtime_error("trace capacity");
    for (std::uint32_t n = 0; n < p.trace_rows; ++n) {
        const auto& s = trace[n];
        o << id << ',' << profile << ',' << s.scenario << ',' << s.index << ',' << s.waits << ','
          << s.submitted.value << ',' << s.filled.value << ',' << s.quota_release.value << ','
          << s.before.value << ',' << s.quantity.value << ',' << s.after.value << ','
          << s.quota_before.value << ',' << s.quota_after.value << ',' << s.credit_lo << ','
          << s.credit_hi << ',' << s.cash.value << ',' << s.fees.value << '\n';
    }
}
void metadata(const std::filesystem::path& dir, std::uint64_t cases) {
    std::ofstream out(dir / "metadata.json");
    out << "{\"source_hash\":\"" << source_hash << "\",\"cases\":" << cases
        << ",\"market_qualification\":false}\n";
}
void new_dir(const std::filesystem::path& p) {
    if (std::filesystem::exists(p))
        throw std::runtime_error("new directory required");
    std::filesystem::create_directories(p);
}
void oracle(const std::filesystem::path& dir) {
    new_dir(dir);
    std::ofstream profiles(dir / "profiles.csv"), out(dir / "scenarios.csv"),
        detail(dir / "steps.csv");
    profiles << "case,position,capacity,horizon,pacing,interval,extra_latency,base_latency,"
                "terminal,now,valid_until,burst\n";
    summary_header(out);
    steps_header(detail);
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 64> trace{};
    std::uint64_t id{};
    for (std::int64_t q : {-3, -1, 0, 1, 3})
        for (std::int64_t c : {0, 1, 2, 100})
            for (std::uint64_t h : {1ULL, 7ULL, 13ULL})
                for (bool pace : {false, true})
                    for (std::uint64_t interval : {0ULL, 5ULL})
                        for (std::uint64_t extra : {0ULL, 3ULL}) {
                            auto fixture_owner = std::make_unique<ScheduleFixture>(q, c, h, pace);
                            auto& f = *fixture_owner;
                            ls::Assumptions a{};
                            a.additional_fill_latency = {extra};
                            a.minimum_interval = {interval};
                            f.input.native_not_before = {100 + interval};
                            auto p = ls::project(f.input, f.ledger, a, *w, trace);
                            profiles << ++id << ',' << q << ',' << c << ',' << h << ',' << pace
                                     << ',' << interval << ',' << extra << ",2,99,100,1000000,1\n";
                            summary(out, id, 0, p);
                            steps(detail, id, 0, p, trace);
                        }
    metadata(dir, id);
}
void output_replay(const std::filesystem::path& account, const std::filesystem::path& dir,
                   bool create) {
    if (create)
        new_dir(dir);
    auto j = DurableSession::open(account);
    auto core = std::make_unique<SessionEngine>(j->engine().config());
    auto w = std::make_unique<ls::Workspace>();
    std::array<ls::Step, 64> trace{};
    std::ofstream out(dir / "scenarios.csv"), detail(dir / "steps.csv"), state(dir / "state.csv");
    summary_header(out);
    steps_header(detail);
    state << "event,kind,time,status,cash,position,fees,financing,pending_buy,pending_sell,quota,"
             "version,credit_lo,credit_hi,digest,wire\n";
    std::uint64_t cursor{}, count{};
    for (;;) {
        auto event = j->read_event(cursor);
        if (event.status == Status::unavailable)
            break;
        if (!event)
            throw std::runtime_error("read");
        const auto& e = event.value;
        auto o = core->apply(e);
        if (!o.consumed)
            throw std::runtime_error("consume");
        state << e.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
              << ',' << static_cast<unsigned>(o.status) << ',' << o.account.cash.value << ','
              << o.account.position.value << ',' << o.account.fees.value << ','
              << o.account.financing.value << ',' << o.account.pending_buy.value << ','
              << o.account.pending_sell.value << ',' << o.risk_capacity_used.value << ','
              << o.risk_version << ',' << o.risk_pacing.credit_lo << ',' << o.risk_pacing.credit_hi
              << ',' << o.digest << ',';
        auto wire = encode_event(e);
        if (!wire)
            throw std::runtime_error("encode");
        constexpr char hex[] = "0123456789abcdef";
        for (auto b : wire.value.view()) {
            const auto x = std::to_integer<unsigned>(b);
            state << hex[x >> 4] << hex[x & 15];
        }
        state << '\n';
        for (unsigned profile = 0; profile < 3; ++profile) {
            ls::Assumptions a{};
            a.resolve_live = profile != 0;
            a.resolution_latency = {3};
            a.extend_constant_model = profile == 2;
            if (profile == 2) {
                a.additional_fill_latency = {5};
                a.minimum_interval = {7};
            }
            const auto before = core->digest();
            auto p = core->project_liquidation(a, *w, trace);
            if (before != core->digest() || core->sequence() != e.sequence)
                throw std::runtime_error("projection mutated core");
            summary(out, e.sequence, profile, p);
            steps(detail, e.sequence, profile, p, trace);
        }
        ++count;
    }
    if (core->digest() != j->engine().digest())
        throw std::runtime_error("digest");
    metadata(dir, count);
}
void trace(const std::filesystem::path& dir) {
    new_dir(dir);
    const auto file = dir / "account.journal";
    {
        RiskDriver d(schedule_config(), file);
        seed_schedule(d);
        auto w = std::make_unique<ls::Workspace>();
        std::array<ls::Step, 64> steps_out{};
        auto p = d.core().project_liquidation({}, *w, steps_out);
        if (p.status != Status::ok)
            throw std::runtime_error("projection");
        const auto count = p.scenarios[0].children;
        for (unsigned n = 0; n < count; ++n) {
            const auto s = steps_out[n];
            d.time = s.submitted.value - 1;
            d.submit(3 + n, -s.quantity.value);
            schedule_fill(d, 3 + n, 3 + n, s.quantity, Side::sell, s.filled);
        }
        if (d.core().account().position.value)
            throw std::runtime_error("not flat");
    }
    output_replay(file, dir, false);
}
int benchmark() {
    auto fixture_owner = std::make_unique<ScheduleFixture>();
    auto& f = *fixture_owner;
    auto w = std::make_unique<ls::Workspace>();
    ls::Assumptions a{};
    std::uint64_t checksum{};
    for (unsigned n = 0; n < 8; ++n)
        checksum += ls::project(f.input, f.ledger, a, *w).completed;
    allocations.store(0);
    counting.store(true);
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned n = 0; n < 256; ++n) {
        auto p = ls::project(f.input, f.ledger, a, *w);
        if (p.status != Status::ok)
            std::abort();
        checksum += p.scenarios[0].completion.value;
    }
    const auto elapsed =
        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count();
    counting.store(false);
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"projections\":256,\"scenarios_per_projection\":4,\"mean_projection_ns\":"
              << elapsed / 256. << ",\"workspace_bytes\":" << sizeof(ls::Workspace)
              << ",\"cpp_dynamic_allocations_in_measured_loops\":" << allocations.load()
              << ",\"checksum\":" << checksum << "}\n";
    return allocations.load() ? 1 : 0;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "benchmark")
            return benchmark();
        if (argc == 3 && std::string_view(argv[1]) == "oracle")
            oracle(argv[2]);
        else if (argc == 3 && std::string_view(argv[1]) == "trace")
            trace(argv[2]);
        else if (argc == 4 && std::string_view(argv[1]) == "replay")
            output_replay(argv[2], argv[3], true);
        else
            throw std::runtime_error(
                "oracle NEW_DIR | trace NEW_DIR | replay JOURNAL NEW_DIR | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
