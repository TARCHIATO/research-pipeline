#include "../scenarios/reference_fixture.hpp"
#include "research/build.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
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
#include <tuple>

namespace {
using OracleKey = std::tuple<double, double, double>;
void oracle(const std::filesystem::path& dir) {
    if (std::filesystem::exists(dir))
        throw std::invalid_argument("Output exists");
    std::filesystem::create_directories(dir);
    std::ofstream cases(dir / "cases.csv"), results(dir / "results.csv"),
        profiles(dir / "profiles.csv");
    for (auto* f : {&cases, &results, &profiles})
        *f << std::setprecision(17);
    cases << "id,fault,cut,scale,epoch,now,f_available,f_until,m_available,m_until,model_available,"
             "basis_available,basis_sequence,basis_quality,context_sequence,context_quality,"
             "context_observation,forecast_observation,context_publication,publication,mapping_"
             "version,context_mapping,source,forecast_source,model_version,forecast_model,horizon,"
             "forecast_horizon,latency,forecast_latency,max_wait,basis_age,pub_age,shape,start,end,"
             "present,origin,reason,support,minimum_support,mean,variance,q10,q50,q90,model_digest_"
             "match,definition_nonzero\n";
    results << "id,n,fallback,status,selection,signal,cause,eligible,entry,exit,deadline,H,T,mu0,"
               "mu1,slice,ready,a,b,c,value,rate,oracle_a,oracle_b,oracle_c\n";
    profiles << "id,fraction,time,drift,remaining_mean\n";
    auto grid = std::make_unique<hjb_candidate::Grid>();
    std::map<OracleKey, hjb_oracle::Solution> refs;
    unsigned case_count{}, result_count{}, profile_count{};
    const auto emit = [&](unsigned id, unsigned fault, unsigned cut, double scale,
                          const hr::Request& r) {
        const auto& m = r.mapping;
        const auto& f = r.forecast;
        const auto& x = r.context;
        cases << id << ',' << fault << ',' << cut << ',' << scale << ',' << f.basis.available.value
              << ',' << x.now.value << ',' << f.available.value << ',' << f.valid_until.value << ','
              << m.available.value << ',' << m.valid_until.value << ',' << m.model_available.value
              << ',' << f.basis.available.value << ',' << f.basis.sequence << ','
              << unsigned(f.basis.quality) << ',' << x.basis.sequence << ','
              << unsigned(x.basis.quality) << ',' << x.observation_event << ',' << f.based_on_event
              << ',' << x.latest_publication_event << ',' << r.publication_event << ',' << m.version
              << ',' << x.mapping_version << ',' << m.source << ',' << f.source << ','
              << m.model_version << ',' << f.model_version << ',' << m.horizon.value << ','
              << f.horizon.value << ',' << m.latency.value << ',' << f.latency.value << ','
              << m.label_max_wait.value << ',' << m.maximum_basis_age.value << ','
              << m.maximum_publication_age.value << ',' << unsigned(m.shape) << ','
              << r.plan.start.value << ',' << r.plan.end.value << ',' << r.present << ','
              << unsigned(f.origin) << ',' << unsigned(f.reason) << ',' << f.support << ','
              << m.minimum_support << ',' << f.mean << ',' << f.residual_second_moment << ','
              << f.q10 << ',' << f.q50 << ',' << f.q90 << ',' << (f.model_sha256 == m.model_sha256)
              << ','
              << std::any_of(m.definition_sha256.begin(), m.definition_sha256.end(),
                             [](auto q) { return q != 0; })
              << '\n';
        const auto converted = hr::convert(r);
        if (converted.status == Status::ok)
            for (unsigned j = 0; j <= 4; ++j) {
                const double u = static_cast<double>(j) / 4,
                             mu = converted.drift_begin +
                                  (converted.drift_end - converted.drift_begin) * u,
                             remaining = .5 * (mu + converted.drift_end) * (1 - u) *
                                         converted.duration_seconds;
                profiles << id << ',' << u << ',' << u * converted.duration_seconds << ',' << mu
                         << ',' << remaining << '\n';
                ++profile_count;
            }
        for (unsigned n : {32U, 64U, 128U})
            for (unsigned fallback = 0; fallback < (fault ? 2U : 1U); ++fallback) {
                const auto b = hr::build(*grid, r, {.4, .3, .4}, n, fallback != 0);
                const auto& c = b.conversion;
                hjb_candidate::Evaluation e{};
                hjb_oracle::Solution ref{};
                if (grid->ready()) {
                    e = hjb_candidate::evaluate(*grid, 0, 1);
                    const auto key =
                        OracleKey{c.duration_seconds,
                                  b.selection == hr::Selection::informed ? c.drift_begin : 0,
                                  b.selection == hr::Selection::informed ? c.drift_end : 0};
                    auto found = refs.find(key);
                    if (found == refs.end()) {
                        const std::array<hjb_oracle::Knot, 2> k{
                            {{0, .4, .3, std::get<1>(key)},
                             {std::get<0>(key), .4, .3, std::get<2>(key)}}};
                        auto v = hjb_oracle::solve({k, .4, 0, 1});
                        if (v.status != Status::ok)
                            throw std::runtime_error("oracle");
                        found = refs.emplace(key, v).first;
                    }
                    ref = found->second;
                }
                results << id << ',' << n << ',' << fallback << ',' << unsigned(b.status) << ','
                        << unsigned(b.selection) << ',' << unsigned(c.status) << ','
                        << unsigned(c.cause) << ',' << c.fallback_eligible << ',' << c.entry.value
                        << ',' << c.exit.value << ',' << c.decision_until.value << ','
                        << c.horizon_seconds << ',' << c.duration_seconds << ',' << c.drift_begin
                        << ',' << c.drift_end << ',' << c.slice_mean << ',' << grid->ready() << ','
                        << e.a << ',' << e.b << ',' << e.c << ',' << e.value << ','
                        << e.unconstrained_sell_rate << ',' << ref.a.high + ref.a.low << ','
                        << ref.b.high + ref.b.low << ',' << ref.c.high + ref.c.low << '\n';
                ++result_count;
            }
        case_count = id;
    };
    for_each_reference(emit);
    for (unsigned fault = 1; fault <= 36; ++fault)
        emit(++case_count, fault, 0, 1, reference_fault(fault));
    PublishedFixture trained;
    std::ofstream model(dir / "bridge.model");
    model << trained.artifact;
    std::ofstream train(dir / "training.csv");
    train << std::setprecision(17) << "x0,x1,x2,x3,y,decision,mature,entry,exit\n";
    std::uint64_t train_count{};
    for (const auto& row : trained.training)
        if (data::membership(row, trained.model.config.split).fold == data::Fold::train) {
            const auto x = data::feature_vector(row.request.features);
            if (!x)
                throw std::runtime_error("train feature");
            for (double v : x.value)
                train << v << ',';
            train << static_cast<double>(row.mid_change_twice) / (2 * money_scale) << ','
                  << row.request.decision.value << ',' << row.mature_at.value << ','
                  << row.entry_due.value << ',' << row.exit_due.value << '\n';
            ++train_count;
        }
    const auto published = trained.request();
    emit(++case_count, 0, 0, 1, published);
    std::ofstream learned(dir / "learned.json");
    const auto& mod = trained.model;
    learned << std::setprecision(17) << "{\"model_sha256\":\""
            << provenance::hex(provenance::sha256(trained.artifact))
            << "\",\"exact_labels\":" << trained.exact_labels
            << ",\"training_rows\":" << train_count
            << ",\"horizon\":" << mod.config.labels.horizon.value
            << ",\"latency\":" << mod.config.labels.latency.value
            << ",\"max_wait\":" << mod.config.labels.max_wait.value
            << ",\"available\":" << mod.config.available.value << ",\"intercept\":" << mod.intercept
            << ",\"mean\":[";
    for (unsigned i = 0; i < 4; ++i)
        learned << (i ? "," : "") << mod.normalizer.mean[i];
    learned << "],\"scale\":[";
    for (unsigned i = 0; i < 4; ++i)
        learned << (i ? "," : "") << mod.normalizer.scale[i];
    learned << "],\"coefficients\":[";
    for (unsigned i = 0; i < 4; ++i)
        learned << (i ? "," : "") << mod.coefficients[i];
    learned << "],\"ridge\":" << mod.config.ridge
            << ",\"public_train_only\":true,\"market_qualification\":false}\n";
    std::ofstream guards(dir / "guards.csv");
    guards << "case,status,ready,reference_until\n";
    auto owned = std::make_unique<hr::Reference>();
    auto base = reference_request();
    for (unsigned k = 0; k <= 10; ++k) {
        auto request = k == 10 ? reference_fault(2) : base;
        auto b = owned->rebuild(request, {.4, .3, .4}, 64, k == 10);
        auto context = request.context;
        auto at = request.plan.start;
        if (k == 1)
            context.now.value = b.reference_until.value + 1;
        if (k == 2)
            ++context.basis.sequence;
        if (k == 3)
            ++context.observation_event;
        if (k == 4)
            ++context.latest_publication_event;
        if (k == 5)
            ++context.mapping_version;
        if (k == 6)
            --context.now.value;
        if (k == 7)
            --at.value;
        if (k == 8)
            at.value = request.plan.end.value + 1;
        if (k == 9) {
            auto bad = request;
            ++bad.forecast.source;
            (void)owned->rebuild(bad, {.4, .3, .4}, 64, true);
        }
        auto e = owned->evaluate(context, at, 1);
        guards << k << ',' << unsigned(e.status) << ',' << owned->ready() << ','
               << b.reference_until.value << '\n';
    }
    std::ofstream meta(dir / "metadata.json");
    meta << "{\"source_hash\":\"" << source_hash << "\",\"cases\":" << case_count
         << ",\"results\":" << result_count << ",\"profiles\":" << profile_count
         << ",\"oracle_keys\":" << refs.size()
         << ",\"scope\":\"D01 reference mapping with explicit exact label window and assumed "
            "constant/decaying profile; real B03 public-train publisher chain, no production "
            "wiring or market calibration\"}\n";
}
void benchmark() {
    auto r = reference_request();
    constexpr unsigned conversions = 65536, builds = 1024;
    auto grid = std::make_unique<hjb_candidate::Grid>();
    auto guarded = std::make_unique<hr::Reference>();
    if (guarded->rebuild(r, {.4, .3, .4}, 64).status != Status::ok)
        throw std::runtime_error("guard benchmark");
    double checksum{};
    allocations = 0;
    counting = true;
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < conversions; ++i) {
        r.forecast.mean = .001 + static_cast<double>(i % 16) / 1000;
        auto c = hr::convert(r);
        if (c.status != Status::ok)
            throw std::runtime_error("conversion benchmark");
        checksum += c.drift_begin;
    }
    const auto middle = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < builds; ++i) {
        auto b = hr::build(*grid, r, {.4, .3, .4}, 64);
        if (b.status != Status::ok)
            throw std::runtime_error("build benchmark");
        checksum += b.conversion.slice_mean;
    }
    const auto built = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < conversions; ++i) {
        const Time at{r.plan.start.value +
                      (r.plan.end.value - r.plan.start.value) * (i % 1024) / 1024};
        const auto e = guarded->evaluate(r.context, at, 1);
        if (e.status != Status::ok)
            throw std::runtime_error("guarded query");
        checksum += e.value + e.unconstrained_sell_rate;
    }
    const auto end = std::chrono::steady_clock::now();
    counting = false;
    std::cout << std::setprecision(17) << "{\"source_hash\":\"" << source_hash
              << "\",\"conversions\":" << conversions << ",\"builds\":" << builds
              << ",\"mean_conversion_ns\":"
              << std::chrono::duration<double, std::nano>(middle - begin).count() / conversions
              << ",\"mean_build_ns\":"
              << std::chrono::duration<double, std::nano>(built - middle).count() / builds
              << ",\"mean_guarded_query_ns\":"
              << std::chrono::duration<double, std::nano>(end - built).count() / conversions
              << ",\"guarded_queries\":" << conversions
              << ",\"grid_bytes\":" << sizeof(hjb_candidate::Grid)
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
            throw std::invalid_argument("oracle NEW_DIR | benchmark");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
