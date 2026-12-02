#include "research/sha256.hpp"
#include "research/target_reference.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <locale>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::target_reference;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
Manifest fixture() {
    Manifest m{"4e0ee0715fd63737799a3f2995a382645224fd5c29a1da55278c5f26defd0785",
               std::string(64, 'b'),
               std::string(64, 'c'),
               std::string(arithmetic_contract()),
               {}};
    for (auto n : payload_names())
        m.files.push_back({n, std::string(64, 'd'), 1});
    return m;
}
std::string read(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void write(const std::filesystem::path& p, const std::string& s) {
    std::filesystem::permissions(p, std::filesystem::perms::owner_all);
    std::ofstream out(p, std::ios::binary);
    out << s;
}
std::string hash(const std::string& s) {
    return provenance::hex(provenance::sha256(s));
}
template <class F> void refused(F f) {
    bool no = false;
    try {
        f();
    } catch (const std::exception&) {
        no = true;
    }
    CHECK(no);
}
void codec() {
    const auto m = fixture();
    const auto text = encode_manifest(m);
    CHECK(!text.empty());
    auto d = decode_manifest(text);
    CHECK(d && d.value == m);
    for (std::size_t n = 0; n < 64; ++n)
        CHECK(!decode_manifest(std::string_view(text).substr(0, n)));
    for (std::size_t n = 0; n < text.size(); ++n)
        if (text[n] == '\n' && n + 1 < text.size())
            CHECK(!decode_manifest(std::string_view(text).substr(0, n + 1)));
    CHECK(!decode_manifest(text + "\n"));
    CHECK(!decode_manifest(std::string(131073, 'x')));
    auto bad = text;
    bad[0] = 'X';
    CHECK(!decode_manifest(bad));
}
void paths() {
    auto m = fixture();
    for (const char* n :
         {"../config", "configs/../source.txt", "/tmp/foo", "", "other", "sealed.ok"}) {
        m = fixture();
        m.files[0].name = n;
        CHECK(encode_manifest(m).empty());
    }
    m = fixture();
    std::swap(m.files[0], m.files[1]);
    CHECK(encode_manifest(m).empty());
    m = fixture();
    m.files[0].size = 16777217;
    CHECK(encode_manifest(m).empty());
    m = fixture();
    m.files.pop_back();
    CHECK(encode_manifest(m).empty());
}
void metadata() {
    struct Grouped final : std::numpunct<char> {
        std::string do_grouping() const override {
            return "\3";
        }
        char do_thousands_sep() const override {
            return ',';
        }
    };
    auto localized = fixture();
    for (auto& file : localized.files)
        file.size = 1234;
    const auto canonical = encode_manifest(localized);
    auto original_locale = std::locale();
    std::locale::global(std::locale(std::locale::classic(), new Grouped));
    const auto encoded_locale = encode_manifest(localized);
    std::locale::global(original_locale);
    CHECK(canonical == encoded_locale);

    auto m = fixture();
    m.producer_source = std::string(64, 'f');
    CHECK(encode_manifest(m).empty());
    for (const char* key : {"offline_research_only", "predeclared_complete_not_best_pnl",
                            "not_demonstrated_in_primary", "market_qualified false",
                            "declared_scenario_not_learned"}) {
        auto t = encode_manifest(fixture());
        const auto at = t.find(key);
        CHECK(at != t.npos);
        t[at] = 'X';
        CHECK(!decode_manifest(t));
    }
    m = fixture();
    m.math_contract = "";
    CHECK(encode_manifest(m).empty());
}
void domain() {
    refused([] { (void)load("/not/a/bundle", std::string(64, 'a'), Use::live_trading); });
    refused([] { (void)load("/not/a/bundle", ""); });
    refused([] { (void)load("/not/a/bundle", std::string(64, 'a'), static_cast<Use>(255)); });
}
void bundle(const std::filesystem::path& base, const char* app,
            const std::filesystem::path& producer, const std::filesystem::path& archive) {
    auto dir = base / ("target-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    const auto root = dir / "bundle";
    const auto id = create(producer, archive, root);
    CHECK(id.size() == 64);
    auto f = load(root, id);
    CHECK(f.manifest().files.size() == 401);
    CHECK(f.config(Role::complete).decision_policy == DecisionPolicy{});
    CHECK(f.config(Role::fixed_sign).decision_policy.variant == DecisionVariant::fixed_sign);
    CHECK(f.policy(Role::fixed_sign) == 1 && f.policy(Role::without_costs) == 11 &&
          f.policy(Role::without_prudence) == 19);
    refused([&] { (void)create(producer, archive, root); });
    refused([&] { (void)load(root, std::string(64, '0')); });
    refused([&] { (void)f.config(static_cast<Role>(255)); });
    auto quotes = ablation::market(ablation::Family::informative, 55207, 256);
    auto o = quotes[0];
    for (int position = -4; position <= 4; ++position)
        for (double mean : {-.003, -.001, 0., .001, .003}) {
            Account a{};
            a.position = {position};
            Forecast forecast{o.stamp,
                              o.stamp.available,
                              {o.stamp.available.value + 1000000},
                              {1000000},
                              mean,
                              .000002,
                              .0003,
                              1};
            const auto d = f.decide(a, forecast, o, o.stamp.available,
                                    {OperationalState::normal, Status::ok, true, true});
            CHECK(d.status == Status::ok && d.policy.decision_id == 0);
            std::int64_t best = -8;
            auto value = [&](std::int64_t q) {
                return q * mean - .0003 * std::abs(q) - .0002 * q * q -
                       .00011 * (std::abs(q - position) + std::abs(q));
            };
            for (std::int64_t q = -7; q <= 8; ++q)
                if (value(q) > value(best) ||
                    (value(q) == value(best) &&
                     (std::abs(q - position) < std::abs(best - position) ||
                      (std::abs(q - position) == std::abs(best - position) &&
                       std::abs(q) < std::abs(best)))))
                    best = q;
            CHECK(d.policy.target.value == best);
        }
    auto configfile = root / "configs/m2f100p0.bin";
    auto original = read(configfile);
    auto bad = original;
    bad[0] = 'X';
    write(configfile, bad);
    refused([&] { (void)load(root, id); });
    write(configfile, original);
    std::ofstream(root / "unknown") << "x";
    refused([&] { (void)load(root, id); });
    std::filesystem::remove(root / "unknown");
    std::filesystem::rename(configfile, dir / "saved.bin");
    std::filesystem::create_symlink(dir / "saved.bin", configfile);
    refused([&] { (void)load(root, id); });
    std::filesystem::remove(configfile);
    std::filesystem::rename(dir / "saved.bin", configfile);
    auto manifest = read(root / "bundle.manifest"), seal = read(root / "sealed.ok");
    auto forged = f.manifest();
    forged.math_contract = std::string(64, '0');
    const auto encoded = encode_manifest(forged);
    write(root / "bundle.manifest", encoded);
    write(root / "sealed.ok", hash(encoded));
    refused([&] { (void)load(root, hash(encoded)); });
    write(root / "bundle.manifest", manifest);
    write(root / "sealed.ok", seal);
    // Cache remains usable after the bundle has moved; hot decisions never reread it.
    auto moved = dir / "moved";
    std::filesystem::rename(root, moved);
    auto runner = f.make_runner(Role::complete);
    auto row = runner->step(o);
    CHECK(row.account.fees.value == 0);
    replay(f, Cohort::public_validation, dir / "public");
    refused([&] { replay(f, Cohort::public_validation, dir / "public"); });
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        const auto output = dir / "consumed";
        execl(app, app, "replay", moved.c_str(), id.c_str(), "consumed", output.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(hash(read(dir / "consumed/core.csv")) == hash(read(moved / "expected-core.csv")));
    CHECK(read(dir / "consumed/replay.json").find("\"new_statistical_confirmation\":false") !=
          std::string::npos);
    std::cout << "bundle=" << moved.string() << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 2)
            throw std::runtime_error("group");
        const std::string group = argv[1];
        if (group == "codec")
            codec();
        else if (group == "paths")
            paths();
        else if (group == "metadata")
            metadata();
        else if (group == "domain")
            domain();
        else if (group == "bundle" && argc == 6)
            bundle(argv[2], argv[3], argv[4], argv[5]);
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
