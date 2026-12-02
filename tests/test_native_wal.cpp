#include "research/build.hpp"
#include "research/native_wal.hpp"
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
using namespace research;
namespace nx = native_execution;
namespace nj = native_actor_journal;
namespace nr = native_run;
namespace nd = native_design;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejects(F f) {
    bool failed{};
    try {
        f();
    } catch (const std::exception&) {
        failed = true;
    }
    CHECK(failed);
}
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    CHECK(f.good());
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const std::filesystem::path& p, std::string_view b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << b;
    f.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
provenance::Digest parse(std::string_view x) {
    provenance::Digest d{};
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (unsigned i = 0; i < 32; ++i)
        d[i] = static_cast<std::uint8_t>(digit(x[2 * i]) * 16 + digit(x[2 * i + 1]));
    return d;
}
std::uint64_t get(std::string_view b, std::size_t at, unsigned n = 8) {
    std::size_t cursor = at;
    return nx::detail::get(b, cursor, n);
}
struct Fake {
    std::string bytes, inner;
    nx::WalInfo info{};
    native_actor::Config cfg = nd::actor_config(13, {3000000000000ULL});
    explicit Fake(const std::filesystem::path& p) {
        auto wal = nj::Durable::create(p, cfg);
        wal.reset();
        bytes = read(p);
        auto chain = provenance::sha256(std::string_view(bytes).substr(0, bytes.size() - 32));
        auto frame = [&](unsigned kind, unsigned count, std::uint64_t seq, std::string_view data) {
            std::string b;
            nx::detail::put(b, 11 + data.size(), 4);
            nx::detail::put(b, (11 + data.size()) ^ 0xffffffffULL, 4);
            nx::detail::hash(b, chain);
            nx::detail::put(b, seq, 8);
            nx::detail::put(b, kind, 1);
            nx::detail::put(b, count, 2);
            b.append(data);
            chain = provenance::sha256(b);
            nx::detail::hash(b, chain);
            bytes += b;
        };
        ns::Generator generator({ns::Family::null, 0, cfg.epoch});
        provenance::Sha256 quotes;
        info.last_output = provenance::sha256("public wire placeholder; not an actor result");
        std::string placeholder(reinterpret_cast<const char*>(info.last_output.data()), 32);
        for (unsigned i = 0; i < nx::wal_batches; ++i) {
            std::string input;
            unsigned count = std::min<unsigned>(256, ns::total - i * 256);
            for (unsigned n = 0; n < count; ++n) {
                const auto q = generator.next();
                CHECK(q);
                const auto b = ns::encode(q.value);
                input.append(reinterpret_cast<const char*>(b.value.bytes.data()), b.value.size);
            }
            CHECK(quotes.update({reinterpret_cast<const std::uint8_t*>(input.data()),
                                 input.size()}) == Status::ok);
            frame(1, count, i + 1, input);
            frame(3, 0, i + 1, placeholder);
        }
        frame(2, 0, nx::wal_commands, {});
        frame(3, 0, nx::wal_commands, placeholder);
        nx::Proof proof{};
        proof.id = {nd::Cohort::validation, 0, 0, 13};
        proof.epoch = cfg.epoch;
        proof.quotes = ns::total;
        proof.source = parse(source_hash);
        proof.build = parse(build_contract_hash);
        proof.quote_hash = quotes.finish();
        auto source = encode_source_config(native_actor::source_profile(cfg));
        auto finance = native_financing::encode(cfg.financing);
        auto eval = native_evaluator::encode(native_evaluator::configuration(cfg));
        std::string src(reinterpret_cast<const char*>(source.value.bytes.data()),
                        source.value.size),
            fin(reinterpret_cast<const char*>(finance.value.bytes.data()), 33),
            ev(reinterpret_cast<const char*>(eval.value.bytes.data()), 69);
        proof.config = provenance::sha256(src);
        proof.financing = provenance::sha256(fin);
        proof.evaluation = provenance::sha256(ev);
        native_actor::View actor{};
        actor.finished = true;
        actor.quotes = ns::total;
        native_evaluator::Summary summary{};
        summary.finished = true;
        summary.quotes = ns::total;
        auto economy = nx::detail::economy(actor, summary);
        proof.final = provenance::sha256(economy);
        nx::View v{proof, src, fin, ev, {}, economy, actor, summary};
        inner = nx::encode_result(v);
        info.bytes = bytes.size();
        info.commands = nx::wal_commands;
        info.hash = provenance::sha256(bytes);
        write(p, bytes);
    }
    std::string result() const {
        return nx::encode_wal_result(inner, info);
    }
};
struct Observe {
    std::uint64_t steps{}, records{}, samples{};
    static void step(void* p, const ns::Quote&, const native_actor::Actor&) noexcept {
        ++static_cast<Observe*>(p)->steps;
    }
    static void record(void* p, const native_actor::Record&) noexcept {
        ++static_cast<Observe*>(p)->records;
    }
    static void sample(void* p, const native_evaluator::Sample&,
                       const native_evaluator::Point&) noexcept {
        ++static_cast<Observe*>(p)->samples;
    }
};
int main(int argc, char** argv) {
    try {
        CHECK(argc == 5);
        const std::string group = argv[1];
        const auto dir =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir);
        const auto path = dir / "actor.wal";
        const std::filesystem::path frozen = argv[3], project = argv[4];
        static_assert(!std::is_default_constructible_v<nx::DurableOutcome> &&
                      !std::is_constructible_v<nx::DurableOutcome, std::string>);
        if (group == "state" || group == "orphan" || group == "quota") {
            nr::Limits limits{};
            if (group == "quota")
                limits.bytes = 1048576;
            auto session = nr::Session::create_fixture(
                dir / "session", frozen, nd::file_hash(frozen / "design.txt"), limits);
            if (group == "state") {
                CHECK(nd::candidates()[12].model_slot == 3 &&
                      nx::selected_version(nd::candidates()[12]) == 0);
                for (const auto& c : nd::candidates())
                    CHECK(nx::selected_version(c) ==
                          (c.policy == nd::Policy::learned ? c.model_slot + 1 : 0));
                auto invalid = nd::candidates()[4];
                invalid.model_slot = 3;
                rejects([&] { (void)nx::selected_version(invalid); });
                const auto before = session->state();
                rejects(
                    [&] { (void)session->reserve_actor_wal({nd::Cohort::validation, 0, 0, 13}); });
                rejects([&] { session->actor_wal_checkpoint(1); });
                CHECK(before == session->state());
            } else if (group == "orphan") {
                session.reset();
                write(dir / "session/wal/orphan.wal", "x");
                rejects([&] {
                    (void)nr::Session::open_fixture(dir / "session", frozen,
                                                    nd::file_hash(frozen / "design.txt"));
                });
            } else {
                session->begin_train();
                for (unsigned i = 0; i < 12; ++i) {
                    nr::Case c{nd::Cohort::train, i / 4, i % 4, 0};
                    session->issue(c);
                    for (unsigned n = 0; n < ns::total; ++n)
                        CHECK(session->next());
                    CHECK(!session->next());
                    session->complete_train(c, "public quota fixture only");
                }
                session->seal_training();
                for (unsigned slot = 0; slot < 3; ++slot) {
                    auto model = read(project / "runs/increment_063_final/public-release/models" /
                                      (std::to_string(slot) + ".model"));
                    session->issue_fit(slot);
                    session->complete_fit(
                        slot, {reinterpret_cast<const std::byte*>(model.data()), model.size()});
                }
                session->begin_validation();
                const auto before = session->state();
                rejects(
                    [&] { (void)session->reserve_actor_wal({nd::Cohort::validation, 0, 0, 13}); });
                CHECK(session->state().phase == nr::Phase::failed &&
                      session->state().issued[1] == 0 && before.issued == session->state().issued);
                CHECK(std::filesystem::is_empty(dir / "session/wal") &&
                      session->owned_bytes() < limits.bytes);
            }
        } else if (group == "readonly" || group == "no_repair" || group == "observer" ||
                   group == "replay") {
            auto cfg = nd::actor_config(13, {3000000000000ULL});
            ns::Generator gen({ns::Family::null, 0, cfg.epoch});
            std::array<ns::Quote, 64> quotes{};
            for (auto& q : quotes)
                q = gen.next().value;
            Observe observed{};
            nj::Observers hooks{&Observe::sample, &observed,      &Observe::record,
                                &observed,        &Observe::step, &observed};
            auto wal = nj::Durable::create_observed(path, cfg,
                                                    native_evaluator::Endpoint::scheduled, hooks);
            wal->append(quotes);
            if (group == "no_repair") {
                wal.reset();
                const auto before = read(path);
                rejects([&] { (void)nj::Durable::verify_closed(path, cfg); });
                CHECK(read(path) == before);
                wal = nj::Durable::open(path, cfg);
                (void)wal->finish();
                wal.reset();
                auto unfinished = read(path);
                unfinished.resize(unfinished.size() - 115);
                write(path, unfinished);
                rejects([&] { (void)nj::Durable::verify_closed(path, cfg); });
                CHECK(read(path) == unfinished);
            } else {
                const auto summary = wal->finish();
                const auto expected = nj::final_digest(wal->view(), summary);
                wal.reset();
                const auto before = read(path);
                const auto counters = observed;
                CHECK(observed.steps == 64 && observed.records > 0 && observed.samples > 0);
                CHECK(::chmod(path.c_str(), 0400) == 0);
                wal = nj::Durable::verify_closed(path, cfg);
                CHECK(nj::final_digest(wal->view(), wal->finish()) == expected &&
                      wal->recovery().quotes == 64 && wal->commands() == 2);
                rejects([&] { wal->append(quotes); });
                CHECK(read(path) == before && observed.steps == counters.steps &&
                      observed.records == counters.records && observed.samples == counters.samples);
                wal.reset();
                if (group == "observer") {
                    auto control = nj::Durable::create(dir / "unobserved.wal", cfg);
                    control->append(quotes);
                    CHECK(nj::final_digest(control->view(), control->finish()) == expected);
                    control.reset();
                    CHECK(read(dir / "unobserved.wal") == before);
                }
                if (group == "replay") {
                    auto abort = [](void*) { throw std::runtime_error("cooperative replay poll"); };
                    rejects([&] {
                        (void)nj::Durable::verify_closed(
                            path, cfg, native_evaluator::Endpoint::scheduled, abort, nullptr);
                    });
                    CHECK(read(path) == before);
                }
            }
        } else {
            Fake fake(path);
            auto canonical = fake.result();
            auto v = nx::decode_wal_result(canonical);
            nx::inspect_wal(path, v);
            if (group == "codec")
                CHECK(nx::encode_wal_result(v.inner, v.wal) == canonical);
            else if (group == "size") {
                auto bad = fake.info;
                ++bad.commands;
                rejects(
                    [&] { (void)nx::decode_wal_result(nx::encode_wal_result(fake.inner, bad)); });
                bad = fake.info;
                ++bad.bytes;
                rejects(
                    [&] { (void)nx::decode_wal_result(nx::encode_wal_result(fake.inner, bad)); });
            } else if (group == "checksum") {
                canonical.back() ^= 1;
                rejects([&] { (void)nx::decode_wal_result(canonical); });
            } else if (group == "semantic") {
                rejects([&] { (void)nj::Durable::verify_closed(path, fake.cfg); });
                CHECK(read(path) == fake.bytes);
            } else if (group == "identity") {
                auto view = nx::decode_result(fake.inner);
                view.proof.id.family = 1;
                rejects([&] {
                    (void)nx::decode_wal_result(
                        nx::encode_wal_result(nx::encode_result(view), fake.info));
                });
            } else {
                auto bytes = fake.bytes;
                const auto header = static_cast<std::size_t>(get(bytes, 12, 4));
                if (group == "header")
                    bytes[177] ^= 1;
                else if (group == "frames")
                    bytes[header + 40] ^= 1;
                else if (group == "source") {
                    bytes[header + 51 + 25] ^= 1;
                    std::size_t at = header;
                    auto chain = provenance::sha256(std::string_view(bytes).substr(0, header - 32));
                    while (at < bytes.size()) {
                        const auto n = static_cast<std::size_t>(get(bytes, at, 4)) + 72;
                        std::copy(chain.begin(), chain.end(),
                                  bytes.begin() + static_cast<std::ptrdiff_t>(at + 8));
                        chain = provenance::sha256(std::string_view(bytes).substr(at, n - 32));
                        std::copy(chain.begin(), chain.end(),
                                  bytes.begin() + static_cast<std::ptrdiff_t>(at + n - 32));
                        at += n;
                    }
                } else if (group == "truncated")
                    bytes.pop_back();
                else
                    throw std::runtime_error("unknown test");
                write(path, bytes);
                auto bad = fake.info;
                bad.hash = provenance::sha256(bytes);
                const auto encoded = nx::encode_wal_result(fake.inner, bad);
                auto result = nx::decode_wal_result(encoded);
                rejects([&] { nx::inspect_wal(path, result); });
            }
        }
        std::filesystem::remove_all(dir);
        std::cout << "OK " << group << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
