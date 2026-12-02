#include "research/native_execution.hpp"
#include <iostream>
#include <type_traits>
#include <unistd.h>
using namespace research;
namespace nx = native_execution;
namespace nr = native_run;
namespace nd = native_design;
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
int main(int argc, char** argv) {
    try {
        CHECK(argc == 4);
        const std::string group = argv[1];
        const auto root =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        const std::filesystem::path frozen = argv[3];
        static_assert(!std::is_default_constructible_v<nx::Outcome> &&
                      !std::is_constructible_v<nx::Outcome, std::string>);
        if (group == "state" || group == "phase" || group == "incomplete") {
            auto s = nr::Session::create_fixture(root / "run", frozen,
                                                 nd::file_hash(frozen / "design.txt"));
            const auto before = s->state();
            rejects([&] { (void)nx::Executor::run(*s, {nd::Cohort::validation, 0, 0, 2}); });
            CHECK(s->state() == before);
            s->begin_train();
            s->issue({nd::Cohort::train, 0, 0, 0});
            rejects([&] { (void)s->source_commitment(); });
            s->stop(provenance::sha256("public execution test complete"));
        } else if (group == "coverage" || group == "coverage_cash") {
            nx::Coverage c{};
            c.left = {100};
            c.right = {1000100};
            c.quote.stamp = {{1, 1, 1}, 1, {100}, {100}, Quality::valid, true};
            c.quote.bid = {10000};
            c.quote.ask = {20000};
            c.covered = nd::reference_coverage(c.quote, c.left, c.right);
            CHECK(c.covered == 1000000);
            auto a = nx::encode_coverage(c);
            CHECK(a.size() == 368);
            c.cash = true;
            c.covered = 0;
            auto b = nx::encode_coverage(c);
            CHECK(a != b && b[48] == std::byte{1});
        } else {
            nx::Proof p{};
            p.id = {nd::Cohort::validation, 0, 0, 13};
            p.epoch = nd::epoch(p.id.cohort, 0, 0).value;
            p.quotes = 80636;
            const auto cfg = nd::actor_config(13, p.epoch);
            const auto source = encode_source_config(native_actor::source_profile(cfg));
            const auto finance = native_financing::encode(cfg.financing);
            const auto eval = native_evaluator::encode(native_evaluator::configuration(cfg));
            const std::string src(reinterpret_cast<const char*>(source.value.bytes.data()),
                                  source.value.size),
                fin(reinterpret_cast<const char*>(finance.value.bytes.data()), 33),
                ev(reinterpret_cast<const char*>(eval.value.bytes.data()), 69);
            p.config = provenance::sha256(src);
            p.financing = provenance::sha256(fin);
            p.evaluation = provenance::sha256(ev);
            native_actor::View actor{};
            actor.quotes = 80636;
            actor.finished = true;
            actor.cash = {100000000000LL};
            native_evaluator::Summary summary{};
            summary.quotes = 80636;
            summary.finished = true;
            summary.return_defined = true;
            summary.initial_defined = true;
            summary.final_defined = true;
            summary.exposure_defined = true;
            summary.initial_equity = summary.final_equity = summary.cash = actor.cash;
            summary.observed = {15000000000};
            summary.fresh = summary.observed;
            summary.score_observed = {10000000000};
            const auto economy = nx::detail::economy(actor, summary);
            CHECK(economy.size() == 752 && provenance::sha256(economy) ==
                                               native_actor_journal::final_digest(actor, summary));
            p.final = provenance::sha256(economy);
            nx::View view{p, src, fin, ev, {}, economy, actor, summary};
            const auto bytes = nx::encode_result(view);
            const auto decoded = nx::decode_result(bytes);
            CHECK(nx::encode_result(decoded) == bytes);
            const auto m = nx::metric(decoded);
            CHECK(m.return_defined && !m.hard_fault && !m.censored && m.simple_return == 0 &&
                  m.covered_ns == 0);
            auto tampered = bytes;
            tampered.back() ^= 1;
            rejects([&] { (void)nx::decode_result(tampered); });
            auto bad = view;
            bad.proof.id.family = 1;
            rejects([&] { (void)nx::decode_result(nx::encode_result(bad)); });
            bad = view;
            bad.proof.id.candidate = 5;
            rejects([&] { (void)nx::decode_result(nx::encode_result(bad)); });
            bad = view;
            bad.proof.final = {};
            rejects([&] { (void)nx::decode_result(nx::encode_result(bad)); });
        }
        std::filesystem::remove_all(root);
        std::cout << "OK " << group << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
