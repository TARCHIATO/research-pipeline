#include "../scenarios/native_fixture.hpp"
#include "research/source_journal.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
void check(bool b, const char* e, int line) {
    ++checks;
    if (!b)
        throw std::runtime_error(std::string(e) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
SourceConfig config() {
    return {native_core_config(), native_composer_config()};
}
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>{f}, {}};
}
void write(const std::filesystem::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary);
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
}
template <class F> void fails(F&& f, JournalFailure expected) {
    bool caught = false;
    try {
        f();
    } catch (const JournalError& e) {
        caught = e.failure() == expected;
    }
    CHECK(caught);
}
std::uint64_t u(const std::string& s, std::size_t at, std::size_t n = 8) {
    std::uint64_t x{};
    for (std::size_t i = 0; i < n; ++i)
        x |= static_cast<std::uint64_t>(static_cast<unsigned char>(s[at + i])) << (8 * i);
    return x;
}
std::vector<SourceInput> inputs() {
    auto source = std::make_unique<NativeFixture>();
    std::vector<SourceInput> v(3);
    auto& s = v[0];
    s.kind = SourceKind::snapshot;
    s.sequence = 1;
    s.available = {1'000'000'005};
    s.observed = source->latest();
    CHECK(source->snapshot(s.snapshot));
    auto& b = v[1];
    b.kind = SourceKind::batch;
    b.sequence = 2;
    b.available = s.available;
    b.count = 1;
    b.publish = true;
    b.events[0] = source->consume();
    auto& next = v[2];
    next.kind = SourceKind::batch;
    next.sequence = 3;
    next.available = {1'001'000'005};
    next.count = 2;
    next.publish = true;
    next.events[0] = source->replace(true, 9999, 1000, {1'001'000'000});
    next.events[1] = source->replace(false, 10001, 100, {1'001'000'001});
    return v;
}
void codec() {
    auto learned = config();
    learned.account.published_forecast.enabled = true;
    CHECK(encode_source_config(learned).status == Status::unsupported);
    bool refused = false;
    try {
        RecordedRuntime runtime(learned);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    auto cfg = config();
    cfg.native.macro.c0 = 1234.5;
    cfg.native.hjb.timestamp_policy = kinetic_hjb::TimestampPolicy::non_decreasing;
    const auto a = encode_source_config(cfg);
    CHECK(a);
    const auto b = decode_source_config(a.value.view());
    CHECK(b && b.value.native.macro.c0 == 1234.5 &&
          b.value.native.hjb.timestamp_policy == kinetic_hjb::TimestampPolicy::non_decreasing);
    const auto c = encode_source_config(b.value);
    CHECK(c && c.value.size == a.value.size &&
          std::equal(c.value.view().begin(), c.value.view().end(), a.value.view().begin()));
    for (std::size_t n = 0; n < a.value.size; ++n)
        CHECK(!decode_source_config(a.value.view().first(n)));
    auto values = inputs();
    SourceInput timer{};
    timer.kind = SourceKind::timer;
    values.push_back(timer);
    SourceInput action{};
    action.kind = SourceKind::action;
    action.action.kind = EventKind::fill;
    action.action.fill = {1, 2, {1, 1, 1}, {3}, {100}, {-5}, {100}, {110}};
    values.push_back(action);
    for (auto i : values) {
        const auto encoded = encode_source_input(i);
        CHECK(encoded);
        const auto decoded = decode_source_input(encoded.value.view());
        CHECK(decoded);
        const auto again = encode_source_input(decoded.value);
        CHECK(again && again.value.size == encoded.value.size &&
              std::equal(again.value.view().begin(), again.value.view().end(),
                         encoded.value.view().begin()));
        for (std::size_t n = 0; n < encoded.value.size; ++n)
            CHECK(!decode_source_input(encoded.value.view().first(n)));
        auto extra = encoded.value;
        extra.bytes[extra.size++] = std::byte{0};
        CHECK(!decode_source_input(extra.view()));
    }
    SourceInput bad{};
    bad.kind = SourceKind::action;
    bad.action.kind = EventKind::native_control;
    CHECK(!encode_source_input(bad));
    bad.action.kind = EventKind::forecast;
    CHECK(!encode_source_input(bad));
    bad.kind = SourceKind::batch;
    bad.count = 65;
    CHECK(!encode_source_input(bad));
    auto full = inputs()[2];
    full.count = 64;
    for (std::size_t n = 2; n < 64; ++n)
        full.events[n] = full.events[0];
    CHECK(encode_source_input(full));
}
void journal(const std::filesystem::path& dir) {
    const auto p = dir / "source.wal";
    auto log = SourceJournal::create(p, config());
    const auto v = inputs();
    for (const auto& i : v)
        log->append(i);
    CHECK(log->sequence() == 3);
    fails([&] { (void)SourceJournal::open(p); }, JournalFailure::locked);
    fails([&] { log->append(v.back()); }, JournalFailure::incompatible);
    std::uint64_t cursor{};
    for (const auto& i : v) {
        const auto a = log->read(cursor);
        CHECK(a && a.value.sequence == i.sequence);
    }
    CHECK(log->read(cursor).status == Status::unavailable);
    log.reset();
    auto restored = SourceJournal::open(p);
    CHECK(restored->recovery().events == 3);
    restored.reset();
    const auto all = read(p);
    for (const auto cut : {std::size_t{1}, std::size_t{7}, std::size_t{12}, std::size_t{30}}) {
        const auto file = dir / ("tail-" + std::to_string(cut));
        write(file, all.substr(0, all.size() - cut));
        fails([&] { (void)SourceJournal::open(file); }, JournalFailure::truncated);
        auto fixed = SourceJournal::open(file, TailPolicy::truncate_incomplete);
        CHECK(fixed->sequence() == 2 && fixed->recovery().truncated_bytes > 0);
    }
    for (const auto where :
         {std::size_t{100}, all.size() - 12, static_cast<std::size_t>(u(all, 8, 4)) + 8}) {
        auto corrupt = all;
        corrupt[where] ^= 1;
        const auto file = dir / ("bad-" + std::to_string(where));
        write(file, corrupt);
        fails([&] { (void)SourceJournal::open(file, TailPolicy::truncate_incomplete); },
              JournalFailure::corrupt);
    }
}
void replay(const std::filesystem::path& dir) {
    const auto v = inputs();
    const auto src = dir / "full.source", acct = dir / "full.account";
    auto run = DurableRecordedRuntime::create(src, acct, config());
    for (const auto& i : v)
        (void)run->append(i);
    const auto digest = run->engine().digest(), events = run->engine().sequence();
    CHECK(events == 5);
    run.reset();
    const auto expected = read(acct);
    auto recovered = DurableRecordedRuntime::open(src, acct);
    CHECK(recovered->engine().digest() == digest);
    recovered.reset();
    CHECK(read(acct) == expected);
    // Simulate crash after the input fsync and after each prefix of its outputs.
    std::vector<std::size_t> boundaries;
    std::size_t at = static_cast<std::size_t>(u(expected, 8, 4));
    boundaries.push_back(at);
    while (at < expected.size()) {
        at += static_cast<std::size_t>(u(expected, at, 4)) + 24;
        boundaries.push_back(at);
    }
    for (std::size_t n = 0; n < boundaries.size(); ++n) {
        const auto a = dir / ("partial-" + std::to_string(n) + ".account");
        write(a, expected.substr(0, boundaries[n]));
        auto fixed = DurableRecordedRuntime::open(src, a);
        CHECK(fixed->engine().digest() == digest && fixed->engine().sequence() == events);
        fixed.reset();
        CHECK(read(a) == expected);
    }
    const auto missing = dir / "missing.account";
    {
        auto fixed = DurableRecordedRuntime::open(src, missing);
        CHECK(fixed->engine().digest() == digest);
    }
    CHECK(read(missing) == expected);
    {
        auto fixed = DurableRecordedRuntime::open(src, acct);
        fails([&] { (void)fixed->append(v.back()); }, JournalFailure::incompatible);
        SourceInput next{};
        next.kind = SourceKind::timer;
        next.available = v.back().available;
        fails([&] { (void)fixed->append(next); }, JournalFailure::poisoned);
    }
    const auto mismatch = dir / "mismatch.account";
    auto rogue = DurableSession::create(mismatch, config().account);
    Event e{};
    e.sequence = 1;
    e.kind = EventKind::timer;
    e.available = v[0].available;
    CHECK(rogue->append(e).committed);
    rogue.reset();
    const auto before = read(mismatch);
    fails([&] { (void)DurableRecordedRuntime::open(src, mismatch); }, JournalFailure::corrupt);
    CHECK(read(mismatch) == before);
    const auto extra = dir / "extra.account";
    write(extra, expected);
    auto longer = DurableSession::open(extra);
    e.sequence = events + 1;
    e.available = v.back().available;
    CHECK(longer->append(e).committed);
    longer.reset();
    fails([&] { (void)DurableRecordedRuntime::open(src, extra); }, JournalFailure::corrupt);
}
void epoch(const std::filesystem::path& dir) {
    auto learned = config();
    learned.account.published_forecast.enabled = true;
    CHECK(encode_source_config(learned).status == Status::unsupported);
    bool refused = false;
    try {
        RecordedRuntime runtime(learned);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    auto cfg = config();
    cfg.account.epoch_source = 11;
    cfg.account.accounting.reconciliation_source = 9;
    const auto src = dir / "epoch.source", acct = dir / "epoch.account";
    auto run = DurableRecordedRuntime::create(src, acct, cfg);
    for (const auto& i : inputs())
        (void)run->append(i);
    SourceInput transition{};
    transition.kind = SourceKind::transition;
    transition.available = {1'002'000'005};
    transition.epoch = {1, 11, cfg.account.identity, cfg.account.identity, {2, 2, 1}, 0};
    transition.next_native = cfg.native;
    auto& next = transition.next_native;
    next.bridge.source.session_id = *lob::domain::SessionId::from_text("DEVREP0009");
    next.bridge.destination = next.units.identity = {2, 2, 1};
    next.bridge.tick_size = next.units.tick = {5000};
    next.bridge.lot_size = next.units.lot = {2};
    next.bridge.price_origin = {20000};
    next.units.window_ticks = 512;
    const auto encoded = encode_source_input(transition);
    CHECK(encoded);
    const auto decoded = decode_source_input(encoded.value.view());
    CHECK(decoded && decoded.value.epoch == transition.epoch &&
          decoded.value.next_native.bridge.tick_size.value == 5000);
    CHECK(run->append(transition).source_status == Status::ok);
    CHECK(run->engine().epoch_pending() &&
          run->engine().account().cash == cfg.account.initial_cash);
    auto source = std::make_unique<NativeFixture>(next.bridge.source, Time{1'002'000'010});
    SourceInput snap{};
    snap.kind = SourceKind::snapshot;
    snap.available = {1'002'000'015};
    snap.observed = source->latest();
    CHECK(source->snapshot(snap.snapshot));
    auto wrong_symbol = snap;
    wrong_symbol.snapshot.instrument.symbol[0] = 'X';
    CHECK(run->append(wrong_symbol).source_status == Status::incompatible);
    CHECK(run->engine().epoch_pending() &&
          run->engine().last_outcome().native_remaining.value == 0);
    CHECK(run->append(snap).source_status == Status::ok);
    SourceInput batch{};
    batch.kind = SourceKind::batch;
    batch.available = {1'002'000'016};
    batch.count = 1;
    batch.publish = true;
    batch.events[0] = source->consume();
    CHECK(run->append(batch).source_status == Status::ok);
    const auto& core = run->engine();
    const auto a = core.account();
    SourceInput action{};
    action.kind = SourceKind::action;
    action.available = {1'002'000'017};
    action.action.kind = EventKind::account_reconciliation;
    action.action.reconciliation = {1,
                                    9,
                                    cfg.account.identity,
                                    a.cash,
                                    a.fees,
                                    a.financing,
                                    a.position,
                                    a.fill_count,
                                    a.correction_count,
                                    a.cash_posting_count,
                                    0,
                                    {1'002'000'016},
                                    action.available};
    CHECK(run->append(action).source_status == Status::ok &&
          run->engine().last_outcome().status == Status::ok);
    action.available = {1'002'000'018};
    action.action = {};
    action.action.kind = EventKind::epoch_commit;
    action.action.epoch_commit = {1, 11, cfg.account.identity};
    (void)run->append(action);
    CHECK(run->engine().epoch().phase == EpochPhase::committed &&
          run->engine().market_identity() == Identity{2, 2, 1});
    CHECK(!run->engine().last_outcome().permission.may_increase);
    const auto digest = run->engine().digest();
    run.reset();
    const auto expected = read(acct);
    std::vector<std::size_t> cuts;
    std::size_t at = static_cast<std::size_t>(u(expected, 8, 4));
    for (unsigned j = 0; at < expected.size(); ++j) {
        if (j >= 4 && j <= 7)
            cuts.push_back(at);
        at += static_cast<std::size_t>(u(expected, at, 4)) + 24;
    }
    for (std::size_t n = 0; n < cuts.size(); ++n) {
        const auto output = dir / ("epoch-cut-" + std::to_string(n));
        write(output, expected.substr(0, cuts[n]));
        auto replayed = DurableRecordedRuntime::open(src, output);
        CHECK(replayed->engine().digest() == digest);
        replayed.reset();
        CHECK(read(output) == expected);
    }
    run = DurableRecordedRuntime::open(src, acct);
    transition.sequence = 0;
    transition.available = {1'003'000'000};
    transition.epoch = {2, 11, cfg.account.identity, {2, 2, 1}, {3, 3, 1}, 0};
    transition.next_native.bridge.destination = transition.next_native.units.identity = {3, 3, 1};
    transition.next_native.bridge.tick_size = transition.next_native.units.tick = {0};
    CHECK(run->append(transition).source_status == Status::invalid);
    CHECK(run->engine().market_identity() == Identity{2, 2, 1});
    const auto bad_digest = run->engine().digest();
    run.reset();
    run = DurableRecordedRuntime::open(src, acct);
    CHECK(run->engine().digest() == bad_digest);
    action.action.kind = EventKind::epoch_begin;
    CHECK(!encode_source_input(action));
}
void admin() {
    auto source = std::make_unique<NativeFixture>();
    auto native = std::make_unique<NativeComposer<>>(native_composer_config());
    auto core = std::make_unique<SessionEngine>(native_core_config());
    NativeSnapshot<64> old{};
    CHECK(source->snapshot(old));
    CHECK(native->bootstrap(old, source->latest(), {1'000'000'005}) == Status::ok);
    CHECK(native->ingest(source->consume(), {1'000'000'005}) == Status::ok);
    const auto emit = [&](const Event& e) { return core->apply(e); };
    Event e{};
    e.sequence = 1;
    e.kind = EventKind::observation;
    e.available = {1'000'000'005};
    e.observation = {{{1, 1, 1}, 1, e.available, e.available, Quality::valid, true},
                     {100'000'000},
                     {100'020'000},
                     {1000},
                     {100}};
    CHECK(emit(e).status == Status::ok);
    e = {};
    e.sequence = 2;
    e.kind = EventKind::native_control;
    e.available = {1'000'000'006};
    e.native = {1, 6, {1, 1, 1}, 1, 1, 1, {1'020'000'005}, {2}, Status::ok};
    CHECK(emit(e).suggested_delta.value == 2);
    e = {};
    e.sequence = 3;
    e.kind = EventKind::submit;
    e.available = {1'000'000'007};
    e.order = {1, 1, {1, 1, 1}, Side::buy, {1}, e.available};
    CHECK(emit(e).status == Status::ok);
    const auto halted = source->status(lob::domain::TradingStatus::Halted, {1'001'000'000});
    CHECK(native->ingest_checked(halted, {1'001'000'005}, *core, emit) == Status::unavailable);
    CHECK(core->last_outcome().generated_cancels == 1 &&
          core->last_outcome().native_remaining.value == 0);
    e = {};
    e.sequence = core->sequence() + 1;
    e.kind = EventKind::fill;
    e.available = {1'001'000'006};
    e.fill = {1, 1, {1, 1, 1}, {1}, {100'020'000}, {1000}, {1'000'000'008}, e.available};
    CHECK(emit(e).account.position.value == 1);
    const auto restart = source->status(lob::domain::TradingStatus::Trading, {1'002'000'000});
    CHECK(native->ingest_checked(restart, {1'002'000'005}, *core, emit) == Status::unavailable);
    CHECK(native->bootstrap_checked(old, {1'002'000'000}, {1'002'000'006}, *core, emit) ==
          Status::incompatible);
    NativeSnapshot<64> fresh{};
    CHECK(source->snapshot(fresh));
    CHECK(native->bootstrap_checked(fresh, source->latest(), {1'002'000'007}, *core, emit) ==
          Status::ok);
    CHECK(core->account().position.value == 1 && core->last_outcome().native_remaining.value == 0);
    CHECK(native->ingest_checked(source->consume(), {1'002'000'008}, *core, emit) == Status::ok);
    const auto warmup = native->publish(*core, emit, {1'002'000'009});
    CHECK(!warmup.macro_ready && !warmup.outcome.permission.may_increase);
    auto changed = fresh;
    changed.instrument.round_lot_size = 100;
    CHECK(native->bootstrap_checked(changed, source->latest(), {1'002'000'010}, *core, emit) ==
          Status::incompatible);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        const auto dir =
            std::filesystem::path(argv[2]) /
            (std::string(argv[1]) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        const std::string group(argv[1]);
        if (group == "codec")
            codec();
        else if (group == "journal")
            journal(dir);
        else if (group == "replay")
            replay(dir);
        else if (group == "admin")
            admin();
        else if (group == "epoch")
            epoch(dir);
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
