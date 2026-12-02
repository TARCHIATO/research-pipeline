#include "../scenarios/diagnostics_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <new>
using namespace research;
using namespace research::qualification;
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
void capture(const std::filesystem::path& dir, const std::string& mode) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output exists");
    std::filesystem::create_directories(dir);
    auto f = diagnostic_fixture(mode == "guarded", mode == "normal", mode == "limit");
    if (mode == "limit") {
        (void)f->risk(true);
        (void)f->next();
        (void)f->next();
        for (unsigned n = 0; n < 4; ++n) {
            diagnostic_constant(*f, 9998);
            (void)f->risk();
        }
    } else {
        diagnostic_warm(*f);
        if (mode == "capped") {
            for (unsigned n = 1; n < 1024; ++n)
                (void)f->next();
            (void)f->next();
            (void)f->risk();
        } else {
            (void)f->risk();
            for (unsigned n = 0; n < 4; ++n)
                (void)f->next();
            (void)f->next(false);
            (void)f->next();
            (void)f->risk(true);
            (void)f->next();
            (void)f->next();
        }
        if (mode == "guarded") {
            auto bad = f->inputs.back();
            bad.sequence = 0;
            bad.available.value++;
            bad.clock.revision++;
            (void)f->append(bad);
            auto boot =
                service_command(*f->runtime, ServiceKind::boot, {bad.available.value + 1}, 2);
            (void)f->append(boot);
        } else if (mode == "normal") {
            const auto end = diagnostics(*f).estimate_deadline;
            SourceInput b{};
            b.kind = SourceKind::batch;
            b.publish = false;
            b.count = 1;
            b.available = {end.value + 1};
            b.events[0] = f->owner->replace(true, 9999, 1000, {b.available.value - 105});
            (void)f->append(b); // source time advances with no account output
            SourceInput timer{};
            timer.kind = SourceKind::timer;
            timer.available = {end.value + 2};
            (void)f->append(timer);
            f->quote_time.value = end.value + 1'000'000;
            f->market();
            (void)f->risk(true);
            (void)f->next();
            (void)f->next();
        }
    }
    auto r =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", f->config);
    std::ofstream csv(dir / "states.csv");
    diagnostic_row(csv, r->recorded_risk_producer_state(), true);
    for (const auto& input : f->inputs) {
        (void)r->append(input);
        diagnostic_row(csv, r->recorded_risk_producer_state());
    }
    const auto expected = diagnostics(*f);
    insist(risk_diagnostics::equal(expected, r->recorded_risk_producer_state()),
           "diagnostic capture equality");
    const auto digest = f->engine->digest();
    r.reset();
    auto cold = DurableRecordedRuntime::open(dir / "source.journal", dir / "cold.account");
    insist(risk_diagnostics::equal(expected, cold->recorded_risk_producer_state()),
           "diagnostic cold equality");
    std::ofstream record(dir / "cold.csv");
    diagnostic_row(record, cold->recorded_risk_producer_state(), true);
    diagnostic_row(record, cold->recorded_risk_producer_state());
    std::ofstream operational(dir / "operational.csv");
    diagnostic_row(operational, cold->risk_producer_state(), true);
    diagnostic_row(operational, cold->risk_producer_state());
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"inputs\":" << f->inputs.size()
         << ",\"events\":" << f->events.size() << ",\"digest\":" << digest << ",\"mode\":\"" << mode
         << "\",\"market_qualification\":false}\n";
}
int benchmark() {
    auto f = diagnostic_fixture(false, true);
    diagnostic_warm(*f);
    const auto digest = f->engine->digest();
    std::uint64_t checksum{};
    counting = true;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned n = 0; n < 65536; ++n) {
        const auto s = diagnostics(*f);
        checksum += s.counters.steps +
                    static_cast<std::uint64_t>(s.estimate.inputs.market_volume.value) +
                    s.recorded_incidents;
    }
    const auto stop = std::chrono::steady_clock::now();
    counting = false;
    insist(f->engine->digest() == digest, "diagnostic reads mutated digest");
    risk_diagnostics::Monitor monitor(f->config.risk_producer,
                                      f->config.account.risk_control.source);
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (std::uint64_t n = 1; n <= 65536; ++n) {
        risk_diagnostics::Meta m{n, 0, {n}, 2};
        monitor.begin(m);
        monitor.finish(m, Status::ok, 0, false);
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    const auto counters = monitor.read({}, {}, true).counters;
    insist(counters.source_inputs == 65536, "diagnostic counter benchmark");
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"queries\":65536,\"query_mean_ns\":"
              << std::chrono::duration<double, std::nano>(stop - start).count() / 65536
              << ",\"source_observations\":65536,\"observation_mean_ns\":"
              << std::chrono::duration<double, std::nano>(end - begin).count() / 65536
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"state_bytes\":" << sizeof(risk_diagnostics::State)
              << ",\"checksum\":" << checksum << ",\"includes_wal_fsync\":false}\n";
    return allocations == 0 ? 0 : 1;
}
void inspect(const std::filesystem::path& source, const std::filesystem::path& account) {
    auto r = DurableRecordedRuntime::open(source, account);
    diagnostic_row(std::cout, r->recorded_risk_producer_state(), true);
    diagnostic_row(std::cout, r->recorded_risk_producer_state());
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "capture") {
            const std::string mode = argv[3];
            if (mode != "normal" && mode != "guarded" && mode != "capped" && mode != "limit")
                return 2;
            capture(argv[2], mode);
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "inspect") {
            inspect(argv[2], argv[3]);
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "benchmark")
            return benchmark();
        return 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
