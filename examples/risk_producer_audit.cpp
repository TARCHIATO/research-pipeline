#include "../scenarios/producer_fixture.hpp"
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
void capture(const std::filesystem::path& dir, bool declared) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output already exists");
    std::filesystem::create_directories(dir);
    ProducerFixture f(false, declared);
    (void)f.risk(true);
    for (unsigned n = 0; n < 10; ++n)
        (void)f.next(!declared, declared ? Quantity{} : Quantity{10});
    (void)f.risk(false, !declared, declared ? Quantity{} : Quantity{10});
    (void)f.next(false, {17}); // invalid in either volume convention
    (void)f.next(!declared, declared ? Quantity{} : Quantity{10}); // cannot heal a broken stream
    (void)f.risk(true);
    for (unsigned n = 0; n < 6; ++n)
        (void)f.next(!declared, declared ? Quantity{} : Quantity{0});
    auto stale = f.inputs.back();
    stale.sequence = 0;
    stale.available.value += 10'000'001;
    (void)f.append(stale);
    f.quote_time.value += 11'000'001;
    f.market();
    (void)f.risk(true);
    for (unsigned n = 0; n < 2; ++n)
        (void)f.next(!declared, declared ? Quantity{} : Quantity{30});
    auto r =
        DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", f.config);
    std::ofstream csv(dir / "states.csv");
    csv << "source,kind,time,source_status,outputs,account_sequence,digest,model_available,version,"
           "sigma,stress,exit,volume,available,until,basis_sequence,basis_available,publisher,"
           "provider,model_version,origin,bid,ask,quote_sequence,quote_available\n";
    for (const auto& input : f.inputs) {
        const auto out = r->append(input);
        const auto s = r->engine().risk_state();
        csv << input.sequence << ',' << static_cast<unsigned>(input.kind) << ','
            << input.available.value << ',' << static_cast<unsigned>(out.source_status) << ','
            << out.outputs << ',' << s.sequence << ',' << s.digest << ',' << s.model_available
            << ',' << s.publication_version << ',' << s.inputs.sigma_h.value << ','
            << s.inputs.stress_move.value << ',' << s.inputs.liquidation_cost.value << ','
            << s.inputs.market_volume.value << ',' << s.inputs.available.value << ','
            << s.inputs.valid_until.value << ',' << s.inputs.basis.sequence << ','
            << s.inputs.basis.available.value << ',' << s.publisher << ',' << s.inputs.source << ','
            << s.inputs.version << ',' << static_cast<unsigned>(s.inputs.origin) << ','
            << s.market.bid.value << ',' << s.market.ask.value << ',' << s.market.stamp.sequence
            << ',' << s.market.stamp.available.value << '\n';
    }
    insist(r->engine().digest() == f.engine->digest(), "Capture/durable producer digest");
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"inputs\":" << f.inputs.size()
         << ",\"events\":" << f.events.size() << ",\"digest\":" << f.engine->digest()
         << ",\"declared\":" << (declared ? "true" : "false")
         << ",\"market_qualification\":false}\n";
}
int benchmark() {
    auto c = producer_config().risk_producer;
    risk_producer::Producer producer(c, 30);
    Observation o{{c.estimator.identity, 1, {1}, {1}, Quality::valid, true},
                  {99999900},
                  {100000100},
                  {1000},
                  {1000}};
    (void)producer.restart(o, {1}, 0);
    constexpr unsigned iterations = 65536;
    std::uint64_t checksum{};
    counting = true;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned n = 1; n <= iterations; ++n) {
        const auto begin = o.stamp.available;
        o.stamp.sequence++;
        o.stamp.available.value += c.estimator.cadence.value;
        o.stamp.exchange = o.stamp.available;
        const auto p = producer.sample({o, begin, {10}, true}, o.stamp.available, 0);
        if (p.ingest != Status::ok || (n >= 2 && p.estimate.status != Status::ok))
            std::abort();
        checksum += static_cast<std::uint64_t>(p.update.inputs.market_volume.value);
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(12) << "{\"source_hash\":\"" << source_hash
              << "\",\"samples\":" << iterations << ",\"mean_ns\":"
              << std::chrono::duration<double, std::nano>(end - start).count() / iterations
              << ",\"cpp_dynamic_allocations\":" << allocations.load()
              << ",\"checksum\":" << checksum << ",\"includes_wal_fsync\":false}\n";
    return allocations == 0 ? 0 : 1;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "benchmark")
            return benchmark();
        if (argc == 4 && std::string(argv[1]) == "capture")
            capture(argv[2], std::string(argv[3]) == "declared");
        else
            return 2;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
