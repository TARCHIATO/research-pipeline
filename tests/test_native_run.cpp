#include "../scenarios/run_fixture.hpp"
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
namespace nr = native_run;
namespace nd = native_design;
namespace fx = qualification::run;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejects(F f) {
    bool rejected{};
    try {
        f();
    } catch (const std::exception&) {
        rejected = true;
    }
    CHECK(rejected);
}
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const std::filesystem::path& p, std::string_view b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << b;
    CHECK(f.good());
}
struct Probe {
    nr::Machine* machine{};
    std::string group;
    bool checked{};
    static void sink(void* p, const nr::Event& emitted, std::string_view) {
        auto& self = *static_cast<Probe*>(p);
        auto& m = *self.machine;
        nr::Event bad{};
        bad.sequence = m.state().sequence + 1;
        if (self.group == "fits" && emitted.kind == nr::Kind::seal_train) {
            bad.kind = nr::Kind::issue_fit;
            bad.artifact = provenance::sha256("wrong dataset bundle");
        } else if (self.group == "bundle" && emitted.kind == nr::Kind::complete_fit &&
                   emitted.slot == 2) {
            bad.kind = nr::Kind::validation;
            bad.artifact = provenance::sha256("wrong model bundle");
        } else if (self.group == "selection" && emitted.kind == nr::Kind::complete &&
                   emitted.id.cohort == nd::Cohort::validation && m.state().completed[1] == 520) {
            bad.kind = nr::Kind::select;
            bad.candidate = 4;
            bad.baseline = 1;
            bad.artifact = m.selection_digest();
        } else if (self.group == "reserve" && emitted.kind == nr::Kind::reserved) {
            bad.kind = nr::Kind::issue;
            bad.id = {nd::Cohort::reserved, 0, 0, 12};
        } else
            return;
        const auto before = m.state();
        CHECK(m.apply(bad) != Status::ok && m.state() == before);
        self.checked = true;
    }
};
int main(int argc, char** argv) {
    try {
        CHECK(argc == 5);
        const std::string g = argv[1];
        const auto dir = std::filesystem::path(argv[2]) / (g + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir);
        const std::filesystem::path frozen = argv[3], reserved = argv[4];
        const auto external = nd::file_hash(frozen / "design.txt");
        const nr::Case c{nd::Cohort::train, 0, 0, 0};
        const auto reason = provenance::sha256("public test stop062");
        if (g == "limits") {
            CHECK(nr::valid({}));
            CHECK(nr::peak_rss() > 0);
            auto l = nr::Limits{};
            l.bytes = 1023;
            CHECK(!nr::valid(l));
            l = {};
            l.rss = 536870913;
            CHECK(!nr::valid(l));
            l = {};
            l.free = 3221225471;
            CHECK(!nr::valid(l));
        } else if (g == "codec" || g == "metric") {
            nr::Event e{};
            e.sequence = 1;
            e.kind = nr::Kind::begin;
            CHECK(nr::decode(nr::encode(e)) == e);
            rejects([&] { (void)nr::decode("bad"); });
            e.bytes = 1;
            rejects([&] { (void)nr::encode(e); });
            auto grid = qualification::design::grid();
            nr::Case id{nd::Cohort::validation, 0, 0, 4};
            auto m = grid[3][0];
            const auto bytes = nr::encode_metric(id, m);
            CHECK(bytes.size() == 92 &&
                  nr::encode_metric(id, nr::decode_metric(id, bytes)) == bytes);
            auto wrong = id;
            wrong.candidate = 5;
            rejects([&] { (void)nr::decode_metric(wrong, bytes); });
            auto bad = bytes;
            bad[91] = 2;
            rejects([&] { (void)nr::decode_metric(id, bad); });
        } else if (g == "sequence" || g == "phases" || g == "pending" || g == "training" ||
                   g == "payload" || g == "duplicate") {
            nr::Machine m;
            nr::Event e{};
            e.sequence = 2;
            e.kind = nr::Kind::begin;
            CHECK(m.apply(e) == Status::gap);
            e.sequence = 1;
            e.kind = nr::Kind::issue;
            e.id = {nd::Cohort::reserved, 0, 0, 4};
            CHECK(m.apply(e) != Status::ok);
            e = {};
            e.kind = nr::Kind::begin;
            fx::event(m, e);
            const auto initial = m.state();
            e = {};
            e.sequence = 2;
            e.kind = nr::Kind::validation;
            e.artifact = reason;
            CHECK(m.apply(e) != Status::ok && m.state() == initial);
            e = {};
            e.kind = nr::Kind::issue;
            e.id = c;
            fx::event(m, e);
            const auto pending = m.state();
            e.sequence = 3;
            CHECK(m.apply(e) != Status::ok && m.state() == pending);
            e.kind = nr::Kind::complete;
            e.artifact = reason;
            e.bytes = 1;
            CHECK(m.apply(e, "x") != Status::ok && m.state() == pending);
            e.artifact = provenance::sha256("x");
            CHECK(m.apply(e, "x") == Status::ok);
            e = {};
            e.sequence = 4;
            e.kind = nr::Kind::issue;
            e.id = c;
            CHECK(m.apply(e) != Status::ok);
            e = {};
            e.sequence = 4;
            e.kind = nr::Kind::seal_train;
            e.artifact = m.training_bundle();
            CHECK(m.apply(e) != Status::ok);
        } else if (g == "selection" || g == "reserve" || g == "fits" || g == "bundle" ||
                   g == "stop" || g == "complete") {
            nr::Machine m;
            Probe probe{&m, g, false};
            fx::rehearse(m, &Probe::sink, &probe, g == "stop");
            if (g == "selection" || g == "reserve" || g == "fits" || g == "bundle")
                CHECK(probe.checked);
            if (g == "stop") {
                CHECK(m.state().phase == nr::Phase::stopped && m.state().candidate == 0 &&
                      m.state().issued[2] == 0);
            } else {
                CHECK(m.state().phase == nr::Phase::awaiting_inference &&
                      m.state().candidate == 7 && m.state().baseline == 1 &&
                      m.state().sequence == 1844);
                CHECK((m.state().completed == std::array<std::uint32_t, 3>{12, 520, 384}));
            }
            nr::Event e{};
            e.sequence = m.state().sequence + 1;
            e.kind = nr::Kind::reserved;
            CHECK(m.apply(e) != Status::ok);
        } else if (g == "reserved_role") {
            rejects([&] {
                (void)nr::Session::create_fixture(dir / "run", reserved,
                                                  nd::file_hash(reserved / "design.txt"));
            });
            CHECK(!std::filesystem::exists(dir / "run"));
        } else if (g == "crash") {
            const auto pid = ::fork();
            CHECK(pid >= 0);
            if (!pid) {
                try {
                    auto s = nr::Session::create_fixture(dir / "run", frozen, external);
                    s->begin_train();
                    s->issue(c);
                    ::_exit(77);
                } catch (...) {
                    ::_exit(78);
                }
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            const auto before = read(dir / "run/control.bin");
            rejects([&] { (void)nr::Session::open_fixture(dir / "run", frozen, external); });
            CHECK(before == read(dir / "run/control.bin"));
        } else if (g == "disk") {
            nr::Limits l{};
            l.bytes = 2048;
            auto s = nr::Session::create_fixture(dir / "run", frozen, external, l);
            s->begin_train();
            s->issue(c);
            fx::drain(*s);
            const std::string large(3000, 'x');
            rejects([&] { s->complete_train(c, large); });
            CHECK(s->state().phase == nr::Phase::failed && s->state().tickets[0] == 3 &&
                  s->owned_bytes() <= l.bytes);
            CHECK(std::filesystem::is_empty(dir / "run/artifacts"));
            rejects([&] { (void)s->next(); });
            s.reset();
            s = nr::Session::open_fixture(dir / "run", frozen, external, l);
            CHECK(s->state().phase == nr::Phase::failed);
        } else if (g == "memory") {
            nr::Limits l{};
            l.rss = nr::peak_rss() + 8388608;
            CHECK(l.rss <= 536870912);
            auto s = nr::Session::create_fixture(dir / "run", frozen, external, l);
            std::vector<char> pages(33554432);
            volatile char* touched = pages.data();
            for (std::size_t i = 0; i < pages.size(); i += 4096)
                touched[i] = 1;
            CHECK(nr::peak_rss() > l.rss);
            rejects([&] { s->checkpoint(); });
            CHECK(s->state().phase == nr::Phase::failed);
        } else {
            auto s = nr::Session::create_fixture(dir / "run", frozen, external);
            s->begin_train();
            if (g == "lock")
                rejects([&] { (void)nr::Session::open_fixture(dir / "run", frozen, external); });
            if (g == "readonly") {
                s->issue(c);
                rejects([&] { s->complete_train(c, "early"); });
                s.reset();
                const auto before = read(dir / "run/control.bin");
                rejects([&] { (void)nr::Session::open_fixture(dir / "run", frozen, external); });
                CHECK(before == read(dir / "run/control.bin"));
            } else if (g == "partial" || g == "corruption") {
                s.reset();
                auto bytes = read(dir / "run/control.bin");
                if (g == "partial")
                    bytes.pop_back();
                else
                    bytes.back() ^= 1;
                write(dir / "run/control.bin", bytes);
                rejects([&] { (void)nr::Session::open_fixture(dir / "run", frozen, external); });
                CHECK(bytes == read(dir / "run/control.bin"));
            } else {
                CHECK(g == "reopen" || g == "lock");
                const auto state = s->state();
                s.reset();
                s = nr::Session::open_fixture(dir / "run", frozen, external);
                CHECK(s->state() == state);
                s->stop(reason);
            }
        }
        std::filesystem::remove_all(dir);
        std::cout << "OK " << g << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
