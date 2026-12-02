#include "../scenarios/shock_fixture.hpp"
#include "research/risk_campaign.hpp"
#include "research/sha256.hpp"
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace research;
namespace rc = research::risk_campaign;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
std::string hash(std::string_view s) {
    return provenance::hex(provenance::sha256(s));
}
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("read");
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
void write(const std::filesystem::path& p, std::string_view s) {
    std::ofstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    f << s;
}
template <class F> void refuses(F&& f) {
    bool bad = false;
    try {
        f();
    } catch (const std::exception&) {
        bad = true;
    }
    CHECK(bad);
}
rc::Seeds values() {
    rc::Seeds s{};
    for (std::size_t i = 0; i < s.size(); ++i)
        s[i] = 300001 + 73 * i;
    return s;
}
const std::string inventory = "public fixture source inventory\n";
rc::Identity identity() {
    return {hash(inventory), std::string(64, 'b'), std::string(64, 'e')};
}
struct Fixture {
    std::unique_ptr<qualification::ScheduleFixture> initial{
        std::make_unique<qualification::ScheduleFixture>(2, 100)};
    risk_shock::Calibration calibration{};
    Fixture() {
        qualification::ShockCase c{};
        c.announced_volume = 1000;
        calibration = qualification::prepare_shock(*initial, c);
    }
    rc::Path path(std::uint64_t seed = 300001) {
        const auto p =
            rc::generate({1, seed, 2, 1, 0, 2}, initial->input.observation, initial->input.inputs);
        CHECK(p);
        return p.value;
    }
};
void codec() {
    const auto s = values();
    const auto text = rc::encode_seeds(s);
    CHECK(rc::decode_seeds(text).value == s);
    auto bad = s;
    bad[1] = bad[0];
    CHECK(rc::encode_seeds(bad).empty());
    bad = s;
    bad[0] = 0;
    CHECK(rc::encode_seeds(bad).empty());
    CHECK(!rc::decode_seeds(text + "1\n"));
    CHECK(!rc::decode_seeds(text.substr(1)));
    CHECK(!rc::decode_seeds(text.substr(0, text.size() - 1)));
    CHECK(rc::protocol().find("primary paired_delta_known_C02_excess_quantity_ns") !=
          std::string::npos);
}
void generator() {
    Fixture f;
    const auto a = f.path(), b = f.path();
    CHECK(a.count == b.count && a.end == b.end);
    for (std::size_t i = 0; i < a.count; ++i)
        CHECK(a.nodes[i].at == b.nodes[i].at && a.nodes[i].quote == b.nodes[i].quote &&
              a.nodes[i].inputs == b.nodes[i].inputs);
    for (std::uint64_t seed = 1; seed <= 64; ++seed)
        for (unsigned family = 0; family < 6; ++family) {
            const auto p = rc::generate({1, seed, 2, 1, family, 2}, f.initial->input.observation,
                                        f.initial->input.inputs);
            CHECK(p && p.value.count >= 7 && p.value.count <= 8);
            auto t = 100ULL;
            for (std::size_t i = 0; i < p.value.count; ++i) {
                const auto& n = p.value.nodes[i];
                CHECK(n.at.value > t && n.inputs.available.value <= n.at.value &&
                      n.quote.stamp.available.value <= n.at.value);
                t = n.at.value;
            }
            CHECK(p.value.end.value > t);
        }
    CHECK(!rc::generate({1, 0, 2, 1, 0, 2}, f.initial->input.observation, f.initial->input.inputs));
    CHECK(!rc::generate({1, 1, 4, 1, 0, 2}, f.initial->input.observation, f.initial->input.inputs));
}
void causality() {
    Fixture f;
    auto a = f.path(), b = a;
    b.nodes[b.count - 2].venue_volume = {0};
    b.nodes[b.count - 1].venue_volume = {0};
    auto w = std::make_unique<risk_path::Workspace>();
    std::array<risk_path::Row, 512> x{}, y{};
    const risk_path::Config c{f.calibration, risk_shock::Policy::constant_size, 1, a.end, 4095};
    auto sx =
        risk_path::run(c, f.initial->input, f.initial->ledger, {a.nodes.data(), a.count}, *w, x);
    auto sy =
        risk_path::run(c, f.initial->input, f.initial->ledger, {b.nodes.data(), b.count}, *w, y);
    CHECK(sx.status == Status::ok && sy.status == Status::ok);
    for (unsigned i = 0; i < sx.rows && x[i].at.value < b.nodes[b.count - 2].at.value; ++i)
        CHECK(x[i].at == y[i].at && x[i].kind == y[i].kind && x[i].cash == y[i].cash &&
              x[i].target == y[i].target);
}
void engine() {
    auto work = std::make_unique<risk_path::Workspace>();
    for (const auto seed : values())
        for (auto q : {2, 8})
            for (auto sign : {-1, 1})
                for (unsigned family = 0; family < 6; ++family)
                    for (auto latency : {2ULL, 5ULL}) {
                        auto initial =
                            std::make_unique<qualification::ScheduleFixture>(q * sign, 100);
                        qualification::ShockCase setup{};
                        setup.reference = q;
                        setup.sign = sign;
                        setup.announced_volume = 1000;
                        setup.latency = latency;
                        const auto cal = qualification::prepare_shock(*initial, setup);
                        const auto p =
                            rc::generate({1, seed, q, sign, family, latency},
                                         initial->input.observation, initial->input.inputs);
                        CHECK(p);
                        for (unsigned policy = 0; policy < 3; ++policy) {
                            const risk_path::Config c{cal, static_cast<risk_shock::Policy>(policy),
                                                      sign, p.value.end, 4095};
                            const auto s =
                                risk_path::run(c, initial->input, initial->ledger,
                                               {p.value.nodes.data(), p.value.count}, *work);
                            CHECK(s.status == Status::ok && s.end == p.value.end &&
                                  s.fills <= s.orders && s.orders <= s.fills + 1);
                            CHECK(s.final_equity.value - s.initial_equity.value ==
                                  s.price_pnl.value - s.execution_cost.value);
                            CHECK(s.flat_completed || family == 1);
                        }
                    }
}
std::filesystem::path session(const std::filesystem::path& root, std::string_view name) {
    std::filesystem::create_directories(root);
    const auto p = root / (std::string(name) + '-' + std::to_string(::getpid()));
    if (!std::filesystem::create_directory(p))
        throw std::runtime_error("new test session");
    std::cout << "session=" << p.string() << '\n';
    return p;
}
void protocol(const std::filesystem::path& root) {
    const auto p = session(root, "protocol") / "study";
    const auto id = identity();
    rc::prepare(p, values(), rc::Role::public_fixture);
    refuses([&] { rc::evaluate(p, std::string(64, '0'), id); });
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    std::filesystem::rename(p / "reserved.seeds", p / "hidden.seeds");
    const auto h = rc::freeze(p, id, inventory);
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    std::filesystem::rename(p / "hidden.seeds", p / "reserved.seeds");
    refuses([&] { rc::evaluate(p, std::string(64, '0'), id); });
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    rc::evaluate(p, h, id);
    CHECK(std::filesystem::exists(p / "evaluation.ok"));
    const auto before = rc::file_sha256(p / "evaluation/summaries.csv");
    refuses([&] { rc::evaluate(p, h, id); });
    refuses([&] { (void)rc::freeze(p, id, inventory); });
    CHECK(rc::file_sha256(p / "evaluation/summaries.csv") == before);
}
void tamper(const std::filesystem::path& root) {
    const auto p = session(root, "tamper") / "study";
    const auto id = identity();
    rc::prepare(p, values(), rc::Role::public_fixture);
    const auto h = rc::freeze(p, id, inventory);
    const auto original = read(p / "protocol.txt");
    write(p / "protocol.txt", original + "changed");
    refuses([&] { rc::evaluate(p, h, id); });
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    write(p / "protocol.txt", original);
    const auto seedtext = read(p / "reserved.seeds");
    write(p / "reserved.seeds", seedtext + "0\n");
    refuses([&] { rc::evaluate(p, h, id); });
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    write(p / "reserved.seeds", seedtext);
    auto changed = id;
    changed.executable = std::string(64, 'a');
    refuses([&] { rc::evaluate(p, h, changed); });
    CHECK(!std::filesystem::exists(p / "opened.ok"));
    write(p / "opened.ok", h + '\n');
    refuses([&] { rc::evaluate(p, h, id); });
    refuses([&] { rc::replay(p, h, id, p.parent_path() / "replay"); });
    CHECK(!std::filesystem::exists(p / "evaluation.ok"));
}
void replay(const std::filesystem::path& root) {
    const auto dir = session(root, "replay"), p = dir / "study";
    const auto id = identity();
    rc::prepare(p, values(), rc::Role::public_fixture);
    const auto h = rc::freeze(p, id, inventory);
    rc::evaluate(p, h, id);
    auto other = id;
    other.build = std::string(64, 'd');
    other.executable = std::string(64, 'a');
    rc::replay(p, h, other, dir / "replay");
    for (const auto n : {"cases.csv", "nodes.csv", "summaries.csv", "trace.csv", "orders.csv",
                         "fills.csv", "pairs.csv"})
        CHECK(rc::file_sha256(p / "evaluation" / n) == rc::file_sha256(dir / "replay" / n));
    write(p / "evaluation/pairs.csv", "tampered\n");
    refuses([&] { rc::replay(p, h, id, dir / "bad"); });
    CHECK(!std::filesystem::exists(dir / "bad"));
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc >= 2 ? argv[1] : "";
        const std::filesystem::path root = argc >= 3 ? argv[2] : "/private/tmp/campaign-tests";
        if (g == "codec")
            codec();
        else if (g == "generator")
            generator();
        else if (g == "causality")
            causality();
        else if (g == "engine")
            engine();
        else if (g == "protocol")
            protocol(root);
        else if (g == "tamper")
            tamper(root);
        else if (g == "replay")
            replay(root);
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
