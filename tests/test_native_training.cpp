#include "../scenarios/native_dataset_fixture.hpp"
#include "research/native_training.hpp"
#include <iostream>
#include <type_traits>
#include <unistd.h>
using namespace research;
namespace nt = native_training;
namespace nd = native_design;
namespace nr = native_run;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejects(F f) {
    bool ok{};
    try {
        f();
    } catch (const std::exception&) {
        ok = true;
    }
    CHECK(ok);
}
nt::Sample sample() {
    nt::Sample s{};
    const std::array<unsigned, 3> indexes{65636, 65736, 66736};
    for (unsigned j = 0; j < 3; ++j) {
        auto& f = s.frames[j];
        const auto n = indexes[j];
        f.source_sequence = n + 5;
        f.account_event = n * 2 + 5;
        f.segment = 1;
        f.snapshot_source = 3;
        f.account_basis = {{1, 1, 1},
                           n + 1,
                           {1000000000ULL + n * 1000000ULL + 3},
                           {1000000000ULL + n * 1000000ULL + 205},
                           Quality::valid,
                           true};
        auto& v = f.features;
        v.quote = {f.account_basis,
                   {(j == 2 ? 10002LL : 9999LL) * 10000},
                   {(j == 2 ? 10004LL : 10001LL) * 10000},
                   {850},
                   {250}};
        v.quote.stamp.full_snapshot = false;
        v.computed = f.account_basis.available;
        v.valid_until = {v.computed.value + 20000000};
        v.spread = {20000};
        v.spread_ticks = {2};
        v.imbalance = 600. / 1100.;
        v.imbalance_known = true;
        v.status = Status::ok;
    }
    auto& row = s.row;
    row.request = {1, s.frames[0].features, s.frames[0].features.computed, 65636};
    row.status = data::LabelStatus::mature;
    row.basis_index = 65636;
    row.entry_index = 65736;
    row.exit_index = 66736;
    row.entry_due = s.frames[1].features.computed;
    row.exit_due = row.mature_at = s.frames[2].features.computed;
    row.mid_change_twice = 60000;
    row.long_net = {8000};
    row.short_net = {-52000};
    return s;
}
struct Poll {
    unsigned count{};
    bool abort{};
    static void run(void* p) {
        auto& s = *static_cast<Poll*>(p);
        ++s.count;
        if (s.abort && s.count == 3)
            throw std::runtime_error("public checkpoint stop");
    }
};
int main(int argc, char** argv) {
    try {
        CHECK(argc == 5);
        const std::string g = argv[1];
        const auto root = std::filesystem::path(argv[2]) / (g + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::filesystem::path frozen = argv[3], reserved = argv[4];
        static_assert(!std::is_default_constructible_v<nt::Fitted> &&
                      !std::is_constructible_v<nt::Fitted, nt::FitProof, std::string_view>);
        if (g == "sample" || g == "labels" || g == "tamper" || g == "identity" || g == "future") {
            auto s = sample();
            const auto b = nt::encode_sample(s);
            CHECK(b.size() == 767 && nt::encode_sample(nt::decode_sample(b)) == b);
            auto bad = b;
            bad[77] ^= 1;
            rejects([&] { (void)nt::decode_sample(bad); });
            s.row.request.decision.value++;
            rejects([&] { (void)nt::encode_sample(s); });
            s = sample();
            s.row.mid_change_twice++;
            rejects([&] { (void)nt::encode_sample(s); });
            s = sample();
            s.frames[2].features.quote.stamp.identity.instrument = 2;
            rejects([&] { (void)nt::encode_sample(s); });
            s = sample();
            s.row.mature_at.value++;
            rejects([&] { (void)nt::encode_sample(s); });
        } else if (g == "case_codec") {
            rejects([&] { (void)nt::decode_case("RPTD063\n"); });
            std::string b(200, 'x');
            rejects([&] { (void)nt::decode_case(b); });
        } else if (g == "proof") {
            nt::FitProof p{};
            p.samples = 106800;
            p.model = provenance::sha256("public wire control, not a fitted model");
            const auto b = nt::encode_fit(p, "public wire control, not a fitted model");
            CHECK(nt::decode_fit(b).proof.samples == 106800);
            auto bad = b;
            bad.back() ^= 1;
            rejects([&] { (void)nt::decode_fit(bad); });
            p.model = {};
            rejects([&] { (void)nt::decode_fit(nt::encode_fit(p, "wrong")); });
        } else if (g == "checkpoint" || g == "checkpoint_abort" || g == "legacy" || g == "parity") {
            qualification::NativeDataReplay replay;
            for (const auto& i : qualification::native_data_inputs())
                (void)replay.append(i);
            qualification::NativeLabels labels(512);
            CHECK(labels.make(replay.tape.frames(), {UINT64_MAX}));
            learning::TrainingConfig c{};
            c.tick = {10000};
            c.labels = qualification::native_label_config();
            c.split = {{2100000000}, {2200000000}, {2300000000}, {0}};
            c.available = {2000000000};
            c.minimum_rows = 128;
            c.minimum_bucket = 16;
            Poll p{};
            p.abort = g == "checkpoint_abort";
            if (p.abort) {
                rejects([&] { (void)learning::fit(labels.rows, c, {&Poll::run, &p}); });
                CHECK(p.count == 3);
            } else {
                const auto a = learning::fit(labels.rows, c),
                           b = learning::fit(labels.rows, c, {&Poll::run, &p});
                CHECK(a && b && p.count > 15 &&
                      learning::encode_model(a.value) == learning::encode_model(b.value));
                const auto n = data::fit_normalizer(labels.rows, c.split);
                CHECK(n && n.value.count == a.value.normalizer.count);
            }
        } else if (g == "reserved_role") {
            rejects([&] {
                (void)nr::Session::create_fixture(root / "run", reserved,
                                                  nd::file_hash(reserved / "design.txt"));
            });
            CHECK(!std::filesystem::exists(root / "run"));
        } else {
            const auto external = nd::file_hash(frozen / "design.txt");
            auto s = nr::Session::create_fixture(root / "run", frozen, external);
            nt::Trainer t(*s);
            CHECK(s->state().phase == nr::Phase::training && t.samples() == 0);
            rejects([&] { (void)t.fit(0); });
            rejects([&] { t.seal(); });
            rejects([&] { s->begin_validation_verified(); });
            s->stop(provenance::sha256("public unit complete"));
            rejects([&] { nt::Trainer invalid(*s); });
        }
        std::filesystem::remove_all(root);
        std::cout << "OK " << g << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
