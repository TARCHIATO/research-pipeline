#include "../scenarios/evaluator_fixture.hpp"
#include "research/native_actor_journal.hpp"
#include <algorithm>
#include <csignal>
#include <fstream>
#include <iostream>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
namespace nj = native_actor_journal;
namespace ns = native_scenario;
namespace ne = native_evaluator;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
std::vector<std::byte> load(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    auto n = f.tellg();
    CHECK(n >= 0);
    std::vector<std::byte> b(static_cast<std::size_t>(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()), n);
    CHECK(f.good());
    return b;
}
void save(const std::filesystem::path& p, const std::vector<std::byte>& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    CHECK(f.good());
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) {
    std::uint64_t v{};
    for (std::size_t i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return v;
}
void put(std::span<std::byte> b, std::size_t at, std::uint64_t v, std::size_t n = 8) {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>(v >> (8 * i));
}
void rehash(std::vector<std::byte>& b, std::size_t begin, std::size_t end) {
    provenance::Sha256 h;
    (void)h.update({reinterpret_cast<const std::uint8_t*>(b.data() + begin), end - begin - 32});
    auto d = h.finish();
    for (std::size_t i = 0; i < 32; ++i)
        b[end - 32 + i] = static_cast<std::byte>(d[i]);
}
template <class F> void rejects(F&& f, JournalFailure expected) {
    bool caught{};
    try {
        f();
    } catch (const JournalError& e) {
        CHECK(e.failure() == expected);
        caught = true;
    }
    CHECK(caught);
}
struct Crash {
    nj::Phase phase{};
    static void hook(void* p, nj::Phase phase, std::uint32_t n) noexcept {
        auto& c = *static_cast<Crash*>(p);
        if (phase == c.phase && (phase != nj::Phase::step_applied || n == 17))
            ::_exit(77);
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        std::string g = argv[1];
        std::filesystem::path dir = std::filesystem::path(argv[2]) / g;
        std::filesystem::create_directories(dir);
        auto path = dir / ("wal_" + std::to_string(::getpid()) + ".bin");
        native_actor::Config config{};
        config.policy = native_actor::Policy::cash;
        ns::Generator gen({ns::Family::persistent, 0, config.epoch});
        std::array<ns::Quote, 64> quotes{};
        for (auto& q : quotes)
            q = gen.next().value;
        if (g == "learned") {
            config = qualification::learned_actor_config();
            auto a = nj::Durable::create(path, config);
            a->append(quotes);
            auto before = a->view();
            a.reset();
            a = nj::Durable::open(path, config);
            CHECK(a->view().digest == before.digest && a->view().quotes == 64);
            auto actual = a->finish();
            ne::Runner baseline(config);
            for (auto& q : quotes)
                CHECK(baseline.step(q) == Status::ok);
            auto expected = baseline.finish();
            CHECK(nj::final_digest(a->view(), actual) ==
                  nj::final_digest(baseline.actor().view(), expected));
        } else if (g == "iofail") {
            auto a = nj::Durable::create(path, config);
            auto before = load(path);
            auto pid = ::fork();
            CHECK(pid >= 0);
            if (pid == 0) {
                (void)std::signal(SIGXFSZ, SIG_IGN);
                struct rlimit limit{};
                if (::getrlimit(RLIMIT_FSIZE, &limit) != 0)
                    ::_exit(8);
                limit.rlim_cur = before.size() + 64;
                if (::setrlimit(RLIMIT_FSIZE, &limit) != 0)
                    ::_exit(8);
                try {
                    rejects([&] { a->append(quotes); }, JournalFailure::io);
                    rejects([&] { a->append(quotes); }, JournalFailure::poisoned);
                } catch (...) {
                    ::_exit(9);
                }
                ::_exit(77);
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            a.reset();
            rejects([&] { (void)nj::Durable::open(path, config); }, JournalFailure::truncated);
            a = nj::Durable::open(path, config, ne::Endpoint::scheduled,
                                  TailPolicy::truncate_incomplete);
            CHECK(a->view().quotes == 0 && a->recovery().truncated_bytes == 64);
            a->append(quotes);
            CHECK(a->view().quotes == 64);
        } else if (g == "finish_crash") {
            {
                auto a = nj::Durable::create(path, config);
                a->append(quotes);
            }
            auto pid = ::fork();
            CHECK(pid >= 0);
            if (pid == 0) {
                Crash crash{nj::Phase::input_synced};
                auto a = nj::Durable::open(path, config, ne::Endpoint::scheduled,
                                           TailPolicy::reject, Crash::hook, &crash);
                (void)a->finish();
                ::_exit(9);
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            auto a = nj::Durable::open(path, config);
            CHECK(a->recovery().completed_uncommitted && a->view().finished && a->commands() == 2 &&
                  a->finish().censored);
        } else if (g.starts_with("crash_")) {
            Crash c{g == "crash_input"     ? nj::Phase::input_synced
                    : g == "crash_step"    ? nj::Phase::step_applied
                    : g == "crash_applied" ? nj::Phase::command_applied
                                           : nj::Phase::commit_synced};
            auto pid = ::fork();
            CHECK(pid >= 0);
            if (pid == 0) {
                auto a =
                    nj::Durable::create(path, config, ne::Endpoint::scheduled, Crash::hook, &c);
                a->append(quotes);
                ::_exit(9);
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            auto a = nj::Durable::open(path, config);
            CHECK(a->commands() == 1 && a->view().quotes == 64 &&
                  a->recovery().completed_uncommitted == (g != "crash_commit"));
            auto actual = a->finish();
            ne::Runner baseline(config);
            for (auto& q : quotes)
                CHECK(baseline.step(q) == Status::ok);
            auto expected = baseline.finish();
            CHECK(nj::final_digest(a->view(), actual) ==
                  nj::final_digest(baseline.actor().view(), expected));
        } else if (g == "full") {
            config = qualification::evaluated_config(1);
            auto pid = ::fork();
            CHECK(pid >= 0);
            if (pid == 0) {
                qualification::CloseoutQuotes source(qualification::ExitCase::short_position);
                auto owner = nj::Durable::create(path, config);
                std::array<ns::Quote, nj::batch_capacity> batch{};
                std::size_t n{};
                for (std::uint32_t tick = 0; tick < ns::warmup + 1000; ++tick) {
                    batch[n++] = source.next();
                    if (n == batch.size() || tick + 1 == ns::warmup + 1000) {
                        owner->append(std::span(batch).first(n));
                        n = 0;
                    }
                }
                if (owner->view().pending_sell.value != 4 ||
                    owner->view().funding.unposted[1].value <= 0)
                    ::_exit(8);
                owner.reset();
                Crash crash{nj::Phase::step_applied};
                owner = nj::Durable::open(path, config, ne::Endpoint::scheduled, TailPolicy::reject,
                                          Crash::hook, &crash);
                for (std::size_t k = 0; k < 32; ++k)
                    batch[k] = source.next();
                owner->append(std::span(batch).first(32));
                ::_exit(9);
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            auto a = nj::Durable::open(path, config);
            CHECK(a->recovery().completed_uncommitted && a->view().quotes == ns::warmup + 1032 &&
                  a->view().pending_sell.value == 4 && a->view().funding.unposted[1].value > 0);
            qualification::CloseoutQuotes source(qualification::ExitCase::short_position);
            for (std::uint64_t n = 0; n < a->view().quotes; ++n)
                (void)source.next();
            std::array<ns::Quote, nj::batch_capacity> batch{};
            std::size_t n{};
            const auto recovered = a->view().quotes;
            for (std::uint64_t tick = recovered; tick < ns::total; ++tick) {
                batch[n++] = source.next();
                if (n == batch.size() || tick + 1 == ns::total) {
                    a->append(std::span(batch).first(n));
                    n = 0;
                }
            }
            auto summary = a->finish();
            CHECK(summary.return_defined && summary.pnl.value == 224933 &&
                  summary.max_drawdown.value == 1575649 && a->view().cash_postings == 45);
            auto d = nj::final_digest(a->view(), summary);
            a.reset();
            a = nj::Durable::open(path, config);
            CHECK(nj::final_digest(a->view(), a->finish()) == d);
        } else {
            auto a = nj::Durable::create(path, config);
            if (g == "create") {
                CHECK(a->commands() == 0 && a->view().quotes == 0);
                rejects([&] { (void)nj::Durable::create(path, config); }, JournalFailure::io);
            } else if (g == "lock") {
                rejects([&] { (void)nj::Durable::open(path, config); }, JournalFailure::locked);
            } else if (g == "binding" || g == "model") {
                a.reset();
                auto before = load(path);
                auto bad = config;
                if (g == "binding")
                    bad.limit = {8};
                else
                    bad = qualification::learned_actor_config();
                rejects([&] { (void)nj::Durable::open(path, bad); }, JournalFailure::incompatible);
                CHECK(load(path) == before);
                rejects([&] { (void)nj::Durable::open(path, config, ne::Endpoint::observed); },
                        JournalFailure::incompatible);
            } else if (g == "invalid" || g == "duplicate" || g == "batch") {
                a->append(quotes);
                auto before = load(path);
                auto bad = quotes;
                if (g == "invalid")
                    bad[0].available.value++;
                else if (g == "batch")
                    bad[1].tick = bad[0].tick;
                rejects(
                    [&] {
                        a->append(g == "batch" ? std::span<const ns::Quote>{}
                                               : std::span<const ns::Quote>{bad});
                    },
                    JournalFailure::incompatible);
                CHECK(load(path) == before && a->commands() == 1);
                std::array<ns::Quote, 257> large{};
                rejects([&] { a->append(large); }, JournalFailure::incompatible);
            } else if (g == "resume" || g == "finish") {
                a->append(quotes);
                auto digest = a->view().digest;
                a.reset();
                a = nj::Durable::open(path, config);
                CHECK(a->view().digest == digest && a->commands() == 1 &&
                      !a->recovery().completed_uncommitted);
                auto s = a->finish();
                CHECK(s.censored && !s.return_defined && a->commands() == 2);
                auto before = load(path);
                CHECK(a->finish().pnl == s.pnl && load(path) == before);
                a.reset();
                a = nj::Durable::open(path, config);
                CHECK(a->view().finished && a->commands() == 2 && a->finish().censored);
                rejects([&] { a->append(quotes); }, JournalFailure::incompatible);
            } else if (g == "header") {
                a.reset();
                auto b = load(path);
                b[20] ^= std::byte{1};
                save(path, b);
                rejects([&] { (void)nj::Durable::open(path, config); }, JournalFailure::corrupt);
                b.resize(15);
                save(path, b);
                rejects(
                    [&] {
                        (void)nj::Durable::open(path, config, ne::Endpoint::scheduled,
                                                TailPolicy::truncate_incomplete);
                    },
                    JournalFailure::truncated);
                CHECK(load(path) == b);
            } else if (g == "tail") {
                a->append(quotes);
                a.reset();
                auto original = load(path);
                auto h = static_cast<std::size_t>(get(original, 12, 4));
                auto first = h + static_cast<std::size_t>(get(original, h, 4)) + 72;
                for (auto cut : {h + 1, h + 7, h + 9, first + 1, first + 8, original.size() - 1}) {
                    auto b = original;
                    b.resize(cut);
                    save(path, b);
                    rejects([&] { (void)nj::Durable::open(path, config); },
                            JournalFailure::truncated);
                    CHECK(load(path) == b);
                    auto x = nj::Durable::open(path, config, ne::Endpoint::scheduled,
                                               TailPolicy::truncate_incomplete);
                    CHECK(x->recovery().truncated_bytes > 0 &&
                          x->view().quotes == (cut < first ? 0 : 64));
                }
            } else if (g == "corruption" || g == "chain" || g == "sequence" || g == "grammar" ||
                       g == "result") {
                a->append(quotes);
                a.reset();
                auto b = load(path);
                auto h = static_cast<std::size_t>(get(b, 12, 4));
                auto end = h + static_cast<std::size_t>(get(b, h, 4)) + 72;
                if (g == "result") {
                    b[end + 51] ^= std::byte{1};
                    rehash(b, end, b.size());
                } else if (g == "corruption")
                    b[h + 80] ^= std::byte{1};
                else {
                    if (g == "chain")
                        b[h + 8] ^= std::byte{1};
                    if (g == "sequence")
                        put(b, h + 40, 2);
                    if (g == "grammar")
                        b[h + 48] = std::byte{9};
                    rehash(b, h, end);
                }
                save(path, b);
                rejects(
                    [&] {
                        (void)nj::Durable::open(path, config, ne::Endpoint::scheduled,
                                                TailPolicy::truncate_incomplete);
                    },
                    JournalFailure::corrupt);
                CHECK(load(path) == b);
            } else
                return 2;
        }
        std::filesystem::remove(path);
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
