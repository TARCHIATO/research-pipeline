#include "../scenarios/history_fixture.hpp"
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

using namespace research;
using namespace research::qualification;
namespace {
void capture(const std::filesystem::path& dir, const std::string& mode) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output exists");
    std::filesystem::create_directories(dir);
    const bool rolling = mode != "session", paced = mode == "paced";
    RiskDriver d(history_config(rolling, paced), dir / "account.journal");
    std::ofstream csv(dir / "events.csv");
    csv << "event,time,kind,status,version,retained,oldest,forgotten,full,exhausted,model_"
           "available,model_status,quota,pending_buy,pacing_available,cash,position,fees,digest,"
           "wire\n";
    const auto write = [&]() {
        const auto& out = d.core().last_outcome();
        const auto h = d.core().risk_publications();
        const auto state = d.core().risk_state();
        csv << d.seq << ',' << d.time << ',' << static_cast<unsigned>(d.last.kind) << ','
            << static_cast<unsigned>(out.status) << ',' << out.risk_version << ',' << h.retained
            << ',' << h.oldest << ',' << h.forgotten_through << ',' << h.full << ',' << h.exhausted
            << ',' << state.model_available << ',' << static_cast<unsigned>(out.risk_status) << ','
            << out.risk_capacity_used.value << ',' << out.account.pending_buy.value << ','
            << out.risk_pacing.available.value << ',' << out.account.cash.value << ','
            << out.account.position.value << ',' << out.account.fees.value << ','
            << d.core().digest() << ',';
        const auto wire = encode_event(d.last);
        insist(static_cast<bool>(wire), "history event encoding");
        constexpr char hex[] = "0123456789abcdef";
        for (auto b : wire.value.view()) {
            const auto v = std::to_integer<unsigned>(b);
            csv << hex[v >> 4] << hex[v & 15U];
        }
        csv << '\n';
    };
    (void)d.market(Status::unavailable);
    write();
    RiskUpdate first{}, latest{};
    for (unsigned n = 0; n < 4096; ++n) {
        const auto expected = rolling || n < 1024 ? Status::ok : Status::capacity;
        (void)d.update({1000}, expected);
        if (n == 0)
            first = d.last.risk_update;
        if (expected == Status::ok)
            latest = d.last.risk_update;
        write();
    }
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = latest;
    (void)d.emit(e, Status::duplicate);
    write();
    e.risk_update.inputs.market_volume.value++;
    (void)d.emit(e, Status::conflict);
    write();
    e.risk_update = latest;
    (void)d.emit(e, Status::duplicate);
    write();
    e.risk_update = first;
    (void)d.emit(e, rolling ? Status::stale : Status::duplicate);
    write();
    (void)d.update({1000}, rolling ? Status::ok : Status::capacity);
    write();
    e = d.last;
    e.risk_update.source++;
    (void)d.emit(e, Status::incompatible);
    write();
    (void)d.update({1000}, rolling ? Status::ok : Status::capacity);
    write();
    const auto digest = d.core().digest();
    const auto count = d.seq;
    const auto history = d.core().risk_publications();
    d.journal.reset();
    auto cold = DurableSession::open(dir / "account.journal");
    insist(cold->engine().digest() == digest, "history cold digest");
    insist(cold->engine().risk_publications().oldest == history.oldest, "history cold oldest");
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"events\":" << count
         << ",\"digest\":" << digest << ",\"rolling\":" << (rolling ? "true" : "false")
         << ",\"paced\":" << (paced ? "true" : "false") << ",\"market_qualification\":false}\n";
}
int benchmark() {
    using Clock = std::chrono::steady_clock;
    auto history = std::make_unique<risk_publications::History>();
    RiskUpdate u{};
    std::uint64_t checksum{};
    counting = true;
    const auto start = Clock::now();
    for (std::uint64_t n = 1; n <= 65536; ++n) {
        u.version = n;
        u.expected_version = n - 1;
        if (!history->insert(u, RiskHistoryPolicy::rolling_window) || !history->find(n))
            std::abort();
        const auto view = history->view(RiskHistoryPolicy::rolling_window);
        if (n > 1024 && history->find(n - 1024))
            std::abort();
        checksum += view.oldest + view.retained;
    }
    const auto stop = Clock::now();
    counting = false;
    RiskDriver d(history_config());
    (void)d.market(Status::unavailable);
    counting = true;
    const auto begin_updates = Clock::now();
    for (unsigned n = 0; n < 4096; ++n) {
        (void)d.update();
        checksum += d.core().last_outcome().risk_version;
    }
    const auto end_updates = Clock::now();
    counting = false;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"history_operations\":65536,\"history_mean_ns\":"
              << std::chrono::duration<double, std::nano>(stop - start).count() / 65536
              << ",\"session_updates\":4096,\"session_update_mean_ns\":"
              << std::chrono::duration<double, std::nano>(end_updates - begin_updates).count() /
                     4096
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"history_bytes\":" << sizeof(risk_publications::History)
              << ",\"legacy_table_bytes\":" << sizeof(FixedTable<RiskUpdate, 1024>)
              << ",\"checksum\":" << checksum << ",\"includes_wal_fsync\":false}\n";
    return allocations == 0 ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "inspect") {
            auto r = DurableSession::open(argv[2]);
            const auto h = r->engine().risk_publications();
            std::cout << "{\"digest\":" << r->engine().digest() << ",\"version\":" << h.newest
                      << ",\"oldest\":" << h.oldest << ",\"forgotten\":" << h.forgotten_through
                      << ",\"retained\":" << h.retained
                      << ",\"exhausted\":" << (h.exhausted ? "true" : "false") << "}\n";
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "benchmark")
            return benchmark();
        if (argc == 4 && std::string(argv[1]) == "capture") {
            const std::string mode = argv[3];
            if (mode != "rolling" && mode != "paced" && mode != "session")
                return 2;
            capture(argv[2], mode);
            return 0;
        }
        return 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
