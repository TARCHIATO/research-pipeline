#include "../scenarios/native_protocol_fixture.hpp"
#include "research/build.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace {
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
std::string inventory() {
    return [&] {
        std::ifstream f(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
                        "build/release/source-manifest.sha256");
        return std::string(std::istreambuf_iterator<char>(f), {});
    }();
}
np::Design design(np::Digest root = protocol_hash("public-root")) {
    np::Design d{};
    d.role = np::Role::public_fixture;
    d.campaign = protocol_hash("public-campaign");
    d.creator_source = protocol_hash("public-source");
    d.seed_commit = provenance::sha256(
        std::string_view(reinterpret_cast<const char*>(root.data()), root.size()));
    return d;
}
void registry() {
    const auto& c = np::candidates();
    CHECK(c.size() == 13);
    for (std::size_t n = 0; n < c.size(); ++n) {
        CHECK(c[n].id == n + 1);
        CHECK(c[n].selectable == (n >= 3 && n < 12));
    }
    for (unsigned n = 0; n < 3; ++n) {
        CHECK(c[n].policy == np::Policy::simple && c[n].limit.value == (2LL << n));
    }
    CHECK(c[12].policy == np::Policy::cash && !c[12].selectable);
    CHECK(c[3].ridge_ppb == 1000000 && c[6].ridge_ppb == 10000000 && c[9].ridge_ppb == 100000000);
}
void profile() {
    const auto c = np::profile();
    auto core = std::make_unique<SessionEngine>(c.account);
    CHECK(core->valid_config());
    auto runtime = std::make_unique<RecordedRuntime>(c);
    CHECK(c.account.risk_control.history == RiskHistoryPolicy::rolling_window &&
          c.service.require_outbox);
    CHECK(c.risk_producer.estimator.volume_mode == risk_estimator::VolumeMode::observed_trades);
    CHECK(c.account.risk_control.budget.max_position.value == 10 &&
          c.account.tracking.max_child.value == 4);
    const auto b = encode_source_config(c);
    CHECK(b);
    CHECK(encode_source_config(decode_source_config(b.value.view()).value).value.bytes ==
          b.value.bytes);
    CHECK(!c.forecast.enabled && c.account.forecast.horizon.value == 1000000000);
    CHECK(c.native.bridge.source.session_id.view() == "NATIVG2049");
    for (unsigned n = 0; n < 16; ++n) {
        const auto again = encode_source_config(np::profile());
        CHECK(again && again.value.size == b.value.size && again.value.bytes == b.value.bytes);
    }
}
void canonical() {
    const auto d = design();
    const auto s = np::encode(d);
    CHECK(np::valid(d) && np::decode(s));
    CHECK(np::decode(s).value == d);
    CHECK(np::commitment(d) == provenance::sha256(s));
    CHECK(!np::decode(s + "\n"));
    CHECK(!np::decode(" " + s));
    for (std::size_t n = 0; n < s.size(); n += 23)
        CHECK(!np::decode(std::string_view(s).substr(0, n)));
    auto bad = d;
    bad.version = 2;
    CHECK(!np::valid(bad) && np::encode(bad).empty());
    bad = d;
    bad.role = static_cast<np::Role>(2);
    CHECK(!np::valid(bad));
    CHECK(s.find("no_automatic_gate_closure") != s.npos && s.find("no_oracle_candidate") != s.npos);
}
void cohorts() {
    CHECK(np::cases(np::Cohort::train) == 12 && np::cases(np::Cohort::validation) == 40 &&
          np::cases(np::Cohort::reserved) == 128);
    const auto root = protocol_hash("public-root");
    const auto d = design(root);
    std::set<std::string> keys;
    for (auto c : {np::Cohort::train, np::Cohort::validation, np::Cohort::reserved})
        for (unsigned f = 0; f < 8; ++f)
            for (unsigned n = 0; n < 16; ++n) {
                const auto key = np::case_key(d, root, c, f, n);
                const bool expected = (np::mask(c) & (1U << f)) && n < np::per_family(c);
                CHECK(static_cast<bool>(key) == expected);
                if (key)
                    CHECK(keys.insert(provenance::hex(key.value)).second);
            }
    CHECK(keys.size() == 180);
    CHECK(!np::case_key(d, protocol_hash("wrong-root"), np::Cohort::train, 0, 0));
    CHECK(!keys.contains(provenance::hex(np::bootstrap_key(d, root).value)));
}
void timing() {
    for (auto c : {np::Cohort::train, np::Cohort::validation, np::Cohort::reserved}) {
        std::uint64_t previous{};
        for (unsigned f = 0; f < 8; ++f)
            for (unsigned n = 0; n < np::per_family(c); ++n) {
                const auto e = np::epoch(c, f, n);
                if (!(np::mask(c) & (1U << f))) {
                    CHECK(!e);
                    continue;
                }
                CHECK(e && e.value.value > previous);
                previous = e.value.value;
                CHECK(e.value.value + 80636000205ULL < (c == np::Cohort::train ? 2000000000000ULL
                                                        : c == np::Cohort::validation
                                                            ? 8000000000000ULL
                                                            : 24000000000000ULL));
            }
    }
    CHECK(!np::epoch(np::Cohort::reserved, 8, 0));
    CHECK(!np::epoch(static_cast<np::Cohort>(7), 0, 0));
}
void random_test() {
    const auto key = protocol_hash("random-public");
    std::uint64_t total{};
    for (std::uint64_t n = 0; n < 1000; ++n) {
        const auto a = np::draw(key, n, 17), b = np::draw(key, n, 17);
        CHECK(a && a.value < 17 && a.value == b.value);
        total += a.value;
    }
    CHECK(total > 6000 && total < 10000);
    CHECK(!np::draw({}, 0, 2) && !np::draw(key, 0, 0));
    CHECK(np::draw(key, UINT64_MAX, UINT64_MAX));
}
void lifecycle() {
    np::Machine m;
    for (const auto& r : protocol_records())
        CHECK(m.apply(r) == Status::ok);
    CHECK(m.state().phase == np::Phase::complete && m.state().issued == 180 &&
          m.state().completed == 180);
    CHECK(!m.can_issue(np::Cohort::reserved, 0, 0));
    CHECK(m.can_replay(np::Cohort::reserved, 0, 0,
                       protocol_hash("PUBLIC_PLACEHOLDER_NOT_MARKET 2 0 0")));
}
void barriers() {
    np::Machine m;
    auto records = protocol_records();
    auto r = records[1];
    r.sequence = 1;
    CHECK(m.apply(r) == Status::wrong_state && m.state().sequence == 0);
    CHECK(m.apply(records[0]) == Status::ok);
    r = records[1];
    r.cohort = np::Cohort::reserved;
    CHECK(m.apply(r) == Status::wrong_state);
    r = records[0];
    r.sequence = 2;
    CHECK(m.apply(r) == Status::wrong_state);
    CHECK(m.apply(records[1]) == Status::ok);
    r = {};
    r.sequence = 3;
    r.kind = np::Kind::finish_train;
    r.fit_count = 3;
    r.trajectories = 12;
    r.artifact = protocol_hash("data");
    r.secondary = protocol_hash("model");
    CHECK(m.apply(r) == Status::wrong_state);
}
void budgets() {
    auto records = protocol_records();
    for (auto& r : records) {
        if (r.kind == np::Kind::finish_train) {
            r.fit_count = 4;
            CHECK(!np::encode_record(r));
            r.fit_count = 3;
        }
        if (r.kind == np::Kind::select) {
            auto bad = r;
            bad.evaluations = 521;
            CHECK(!np::encode_record(bad));
            bad = r;
            bad.candidate = 13;
            CHECK(!np::encode_record(bad));
        }
    }
    np::Machine m;
    for (auto r : records) {
        if (r.kind == np::Kind::select) {
            r.exposure_gap_ppm = 100001;
            const auto before = m.state();
            CHECK(m.apply(r) == Status::incompatible && m.state() == before);
            return;
        }
        CHECK(m.apply(r) == Status::ok);
    }
    CHECK(false);
}
void selection() {
    np::Machine m;
    for (const auto& r : protocol_records(true))
        CHECK(m.apply(r) == Status::ok);
    CHECK(m.state().phase == np::Phase::stopped);
    np::Record r{};
    r.sequence = m.state().sequence + 1;
    r.kind = np::Kind::begin;
    r.cohort = np::Cohort::reserved;
    CHECK(m.apply(r) == Status::wrong_state);
}
void fits() {
    np::Machine failed;
    for (const auto& r : protocol_records()) {
        CHECK(failed.apply(r) == Status::ok);
        if (r.kind == np::Kind::issue_fit) {
            auto bad = r;
            bad.sequence = failed.state().sequence + 1;
            bad.kind = np::Kind::fail_fit;
            bad.artifact = protocol_hash("public fit failure");
            CHECK(failed.apply(bad) == Status::ok && failed.state().phase == np::Phase::failed);
            bad.kind = np::Kind::complete_fit;
            bad.sequence++;
            CHECK(failed.apply(bad) == Status::wrong_state);
            break;
        }
    }
    np::Machine m;
    for (const auto& r : protocol_records()) {
        CHECK(m.apply(r) == Status::ok);
        if (r.kind == np::Kind::complete_fit && r.ordinal == 2) {
            auto extra = r;
            extra.sequence = m.state().sequence + 1;
            extra.kind = np::Kind::issue_fit;
            extra.ordinal = 3;
            CHECK(m.apply(extra) == Status::invalid);
            extra.ordinal = 0;
            CHECK(m.apply(extra) == Status::wrong_state);
            return;
        }
    }
    CHECK(false);
}
void codec() {
    for (const auto& r : protocol_records()) {
        const auto b = np::encode_record(r);
        CHECK(b && b.value.size == 270);
        CHECK(np::decode_record(b.value.view()).value == r);
        for (std::size_t n = 0; n < b.value.size; n += 7)
            CHECK(!np::decode_record(b.value.view().first(n)));
        auto extra = b.value;
        extra.bytes[extra.size++] = std::byte{0};
        CHECK(!np::decode_record(extra.view()));
    }
    np::Record bad{};
    bad.sequence = 1;
    bad.kind = np::Kind::begin;
    bad.artifact = protocol_hash("unused-field");
    CHECK(!np::encode_record(bad));
}
void goal() {
    np::GoalEvidence e{128, 4095, 10000, 990000, 0, 0, true, true, .01, .1, -.02};
    CHECK(np::assess_goal(e) == np::Goal::criteria_met);
    auto b = e;
    b.net_mean_lower = 0;
    CHECK(np::assess_goal(b) == np::Goal::not_demonstrated);
    b = e;
    b.mdd_delta_upper = 0;
    CHECK(np::assess_goal(b) == np::Goal::not_demonstrated);
    b = e;
    b.sharpe_defined = false;
    CHECK(np::assess_goal(b) == np::Goal::inconclusive);
    b = e;
    b.censored = 1;
    CHECK(np::assess_goal(b) == np::Goal::inconclusive);
    b = e;
    b.net_mean_lower = std::numeric_limits<double>::quiet_NaN();
    CHECK(np::assess_goal(b) == np::Goal::inconclusive);
    b = e;
    b.mdd95_delta = .0001;
    CHECK(np::assess_goal(b) == np::Goal::not_demonstrated);
    b = e;
    b.worst_mdd_delta = .0001;
    CHECK(np::assess_goal(b) == np::Goal::not_demonstrated);
}
void durable(const std::filesystem::path& dir) {
    const auto f = np::freeze(dir / "design", np::Role::public_fixture, inventory());
    CHECK(np::load(dir / "design", f.external).design == f.design);
    auto ledger = np::Ledger::create(dir / "design", f.external);
    CHECK(ledger->state().phase == np::Phase::frozen);
    bool locked = false;
    try {
        auto other = np::Ledger::open(dir / "design", f.external);
    } catch (const JournalError& e) {
        locked = e.failure() == JournalFailure::locked;
    }
    CHECK(locked);
    const auto records = protocol_records();
    np::Digest first{};
    for (const auto& r : records) {
        const auto out = ledger->append(r);
        CHECK(out);
        if (r.kind == np::Kind::issue && r.cohort == np::Cohort::train && r.family == 0 &&
            r.ordinal == 0)
            first = out.value;
    }
    CHECK(
        ledger
            ->replay(np::Cohort::train, 0, 0, protocol_hash("PUBLIC_PLACEHOLDER_NOT_MARKET 0 0 0"))
            .value == first);
    const auto state = ledger->state();
    ledger.reset();
    ledger = np::Ledger::open(dir / "design", f.external);
    CHECK(ledger->state() == state);
    ledger.reset();
    std::cout << "protocol=" << dir / "design" << " commitment=" << provenance::hex(f.external)
              << '\n';
}
void once(const std::filesystem::path& dir) {
    const auto f = np::freeze(dir / "design", np::Role::public_fixture, inventory());
    auto ledger = np::Ledger::create(dir / "design", f.external);
    auto records = protocol_records();
    for (std::size_t n = 0; n < 3; ++n)
        CHECK(ledger->append(records[n]));
    auto duplicate = records[2];
    duplicate.sequence = 4;
    CHECK(!ledger->append(duplicate));
    ledger.reset();
    ledger = np::Ledger::open(dir / "design", f.external);
    CHECK(!ledger->append(duplicate));
    auto fail = records[3];
    fail.kind = np::Kind::fail_case;
    CHECK(ledger->append(fail));
    CHECK(ledger->state().phase == np::Phase::failed);
    CHECK(!ledger->replay(np::Cohort::train, 0, 0, fail.artifact));
}
void corrupt(const std::filesystem::path& dir) {
    const auto f = np::freeze(dir / "design", np::Role::public_fixture, inventory());
    {
        auto l = np::Ledger::create(dir / "design", f.external);
        CHECK(l->append(protocol_records()[0]));
    }
    auto file = dir / "design/progress.journal";
    {
        std::fstream io(file, std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(80);
        io.put('x');
    }
    bool rejected = false;
    try {
        auto l = np::Ledger::open(dir / "design", f.external);
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
    const auto truncated = np::freeze(dir / "truncated", np::Role::public_fixture, inventory());
    {
        auto l = np::Ledger::create(dir / "truncated", truncated.external);
        CHECK(l->append(protocol_records()[0]));
    }
    std::filesystem::resize_file(dir / "truncated/progress.journal", 60);
    rejected = false;
    try {
        auto l = np::Ledger::open(dir / "truncated", truncated.external);
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
    {
        std::fstream root(dir / "truncated/seed.root",
                          std::ios::binary | std::ios::in | std::ios::out);
        root.put('x');
    }
    rejected = false;
    try {
        (void)np::load(dir / "truncated", truncated.external);
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
    auto external = f.external;
    external[0] ^= 1;
    rejected = false;
    try {
        (void)np::load(dir / "design", external);
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        const std::string group = argv[1];
        const auto dir =
            std::filesystem::path(argv[2]) /
            (group + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        if (group == "registry")
            registry();
        else if (group == "profile")
            profile();
        else if (group == "canonical")
            canonical();
        else if (group == "cohorts")
            cohorts();
        else if (group == "timing")
            timing();
        else if (group == "random")
            random_test();
        else if (group == "lifecycle")
            lifecycle();
        else if (group == "barriers")
            barriers();
        else if (group == "budgets")
            budgets();
        else if (group == "selection")
            selection();
        else if (group == "fits")
            fits();
        else if (group == "codec")
            codec();
        else if (group == "goal")
            goal();
        else if (group == "durable")
            durable(dir);
        else if (group == "once")
            once(dir);
        else if (group == "corrupt")
            corrupt(dir);
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
