#include "../scenarios/forecast_native_fixture.hpp"
#include "../scenarios/native_dataset_fixture.hpp"
#include <chrono>
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace nd = research::native_dataset;
namespace {
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
NativeDataReplay replay(std::size_t n = 512, bool reset = true) {
    NativeDataReplay d(native_data_config(), n);
    for (const auto& i : native_data_inputs(n, reset))
        CHECK(d.append(i).source_status == Status::ok);
    CHECK(d.tape.status() == Status::ok);
    CHECK(d.tape.frames().size() == n);
    return d;
}
void stream() {
    native_features::Stream s({{10000}, {10000000}});
    Observation q{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                  {99990000},
                  {100010000},
                  {1000},
                  {100}};
    s.observe(q, {1000});
    CHECK(s.state().features.status == Status::unavailable);
    s.snapshot();
    s.observe(q, {1000});
    CHECK(s.state().feature_reset);
    q.stamp.sequence++;
    q.stamp.available.value++;
    q.bid_size = {900};
    s.observe(q, q.stamp.available);
    CHECK(!s.state().feature_reset && s.state().features.ofi_event.value == -100);
    CHECK(s.state().features.quote.stamp.full_snapshot && !s.canonical().quote.stamp.full_snapshot);
    q.stamp.sequence += 2;
    s.observe(q, q.stamp.available);
    CHECK(s.state().snapshot_required);
    CHECK(s.canonical().quote.stamp.quality == Quality::invalid);
}
void source() {
    auto d = replay();
    CHECK(!d.config.forecast.enabled);
    const auto frames = d.tape.frames();
    CHECK(frames[0].features.quote.stamp.full_snapshot);
    CHECK(!frames[1].features.quote.stamp.full_snapshot);
    CHECK(frames[1].features.ofi_event.value != 0);
    CHECK(frames[0].source_sequence == 2 && frames[0].snapshot_source == 1);
    for (const auto& f : frames)
        CHECK(f.account_basis.full_snapshot && f.features.status == Status::ok);
}
void parity() {
    auto c = forecast_native_config();
    c.account.forecast.ttl = {10'000'000};
    auto d = std::make_unique<NativeDataReplay>(c, 512);
    for (const auto& i : native_data_inputs()) {
        CHECK(d->append(i).source_status == Status::ok);
        const auto* live = d->runtime->forecast_state();
        CHECK(live);
        if (d->tape.frames().empty())
            continue;
        CHECK(live->features == d->tape.state().features);
        CHECK(live->feature_reset == d->tape.state().feature_reset);
        if (live->features.status == Status::ok) {
            CHECK(data::feature_vector(live->features).value ==
                  data::feature_vector(d->tape.frames().back().features).value);
            CHECK(live->publication.basis == d->tape.frames().back().account_basis);
        }
    }
}
void labels() {
    auto d = replay();
    NativeLabels l(512);
    CHECK(l.make(d.tape.frames(), {UINT64_MAX}));
    unsigned mature{}, discontinuity{};
    for (const auto& row : l.rows) {
        if (row.status == data::LabelStatus::mature) {
            ++mature;
            const auto& a = l.quotes[row.entry_index];
            const auto& b = l.quotes[row.exit_index];
            CHECK(row.entry_due.value == row.request.decision.value + 1000000);
            CHECK(row.exit_due.value == row.entry_due.value + 2000000);
            CHECK(row.mid_change_twice == b.bid.value + b.ask.value - a.bid.value - a.ask.value);
            CHECK(row.long_net.value == b.bid.value - a.ask.value - 2000);
            CHECK(row.short_net.value == a.bid.value - b.ask.value - 2000);
        } else if (row.status == data::LabelStatus::discontinuity)
            ++discontinuity;
    }
    CHECK(mature == 506 && discontinuity == 3);
    // Account snapshots alone create a new segment at every quote: regression witness.
    auto original = l.quotes;
    auto requests = l.requests;
    for (std::size_t n = 0; n < original.size(); ++n) {
        original[n].stamp.full_snapshot = true;
        requests[n].features.quote = original[n];
    }
    CHECK(data::make_labels(original, requests, native_label_config(), {UINT64_MAX}, l.workspace,
                            l.rows));
    for (const auto& row : l.rows)
        CHECK(row.status != data::LabelStatus::mature);
}
void resets() {
    auto d = replay();
    const auto f = d.tape.frames();
    CHECK(f[255].segment == 1 && f[256].segment == 2 && f[256].features.quote.stamp.full_snapshot);
    CHECK(f[256].features.ofi_event.value == 0 && f[256].features.ofi_since_snapshot.value == 0);
    CHECK(f[256].snapshot_source > f[255].source_sequence);
    NativeLabels l(512);
    CHECK(l.make(f, {UINT64_MAX}));
    for (std::size_t n = 253; n < 256; ++n)
        CHECK(l.rows[n].status == data::LabelStatus::discontinuity);
}
void cutoff() {
    auto d = replay();
    auto frames = std::vector<nd::Frame>(d.tape.frames().begin(), d.tape.frames().end());
    const auto cutoff = frames[100].account_basis.available;
    NativeLabels a(101), b(101);
    const auto result = a.make(frames, cutoff);
    CHECK(result && result.value == 101);
    for (std::size_t n = 101; n < frames.size(); ++n) {
        frames[n].version = 999;
        frames[n].features.imbalance = std::numeric_limits<double>::quiet_NaN();
    }
    CHECK(b.make(frames, cutoff));
    for (std::size_t n = 0; n < 101; ++n) {
        CHECK(a.rows[n].status == b.rows[n].status);
        CHECK(a.rows[n].mid_change_twice == b.rows[n].mid_change_twice);
        CHECK(a.rows[n].mature_at.value <= cutoff.value);
    }
    CHECK(!b.make(frames, {UINT64_MAX}));
}
void capacity() {
    NativeDataReplay d(native_data_config(), 1);
    for (const auto& i : native_data_inputs(4, false))
        (void)d.append(i);
    CHECK(d.tape.status() == Status::capacity && d.tape.frames().size() == 1);
    auto full = replay(8, false);
    NativeLabels small(7);
    CHECK(small.make(full.tape.frames(), {UINT64_MAX}).status == Status::capacity);
}
void codec() {
    auto d = replay(8, false);
    for (const auto& f : d.tape.frames()) {
        const auto b = nd::encode(f);
        CHECK(b);
        CHECK(b.value.size == 222);
        const auto c = nd::decode(b.value.view());
        CHECK(c && c.value == f);
        for (std::size_t n = 0; n < b.value.size; ++n)
            CHECK(!nd::decode(b.value.view().first(n)));
        auto extra = b.value;
        extra.bytes[extra.size++] = std::byte{0};
        CHECK(!nd::decode(extra.view()));
    }
    auto f = d.tape.frames()[0];
    f.features.imbalance = std::numeric_limits<double>::quiet_NaN();
    CHECK(!nd::encode(f));
    f = d.tape.frames()[0];
    f.account_basis.sequence++;
    CHECK(!nd::encode(f));
    f = d.tape.frames()[0];
    f.snapshot_source = f.source_sequence + 1;
    CHECK(!nd::encode(f));
    f = d.tape.frames()[0];
    f.features.quote.bid = {INT64_MIN};
    f.features.quote.ask = {INT64_MAX};
    CHECK(!nd::encode(f));
    f = d.tape.frames()[0];
    f.features.status = Status::gap;
    CHECK(!nd::encode(f));
}
void provenance_test() {
    auto a = replay(16, false), b = replay(16, false);
    const auto ha = nd::digest(a.tape.frames()), hb = nd::digest(b.tape.frames());
    CHECK(ha && hb && ha.value == hb.value);
    auto frames = std::vector<nd::Frame>(a.tape.frames().begin(), a.tape.frames().end());
    frames[0].account_event++;
    CHECK(nd::digest(frames).value != ha.value);
    frames[0].source_sequence = 0;
    CHECK(!nd::digest(frames));
}
void fit() {
    auto d = replay();
    NativeLabels l(512);
    CHECK(l.make(d.tape.frames(), {UINT64_MAX}));
    learning::TrainingConfig c{};
    c.tick = {10000};
    c.labels = native_label_config();
    c.split = {{2100000000}, {2200000000}, {2300000000}, {0}};
    c.available = {2000000000};
    c.minimum_rows = 128;
    c.minimum_bucket = 16;
    c.version = 48;
    const auto m = learning::fit(l.rows, c);
    CHECK(m && m.value.normalizer.count == 506);
    auto live = native_data_config();
    const auto artifact = learning::encode_model(m.value);
    CHECK(!artifact.empty());
    live.account.published_forecast = {
        true,   false, 81, 48, 16, provenance::sha256(artifact), c.available, c.labels.latency,
        c.tick, true};
    live.forecast.enabled = true;
    live.forecast.model_size = static_cast<std::uint16_t>(artifact.size());
    std::copy(artifact.begin(), artifact.end(), live.forecast.model.begin());
    NativeDataReplay p(live, 64);
    unsigned learned{};
    for (const auto& i : native_data_inputs(64, false, {3000000000})) {
        CHECK(p.append(i).source_status == Status::ok);
        const auto* f = p.runtime->forecast_state();
        if (f->publication.origin == ForecastOrigin::learned)
            ++learned;
    }
    CHECK(learned == 64);
}
void invalid() {
    std::array<nd::Frame, 4> storage{};
    nd::Tape tape({1, 1, 1}, {{10000}, {10000000}}, storage);
    tape.snapshot(0, {1});
    CHECK(tape.status() == Status::gap);
    nd::Tape other({1, 1, 1}, {{10000}, {10000000}}, storage);
    other.snapshot(2, {100});
    other.invalidate(1, {100});
    CHECK(other.status() == Status::gap);
    nd::Tape wrong({}, {{10000}, {10000000}}, storage);
    CHECK(wrong.status() == Status::invalid);
}
void observer() {
    NativeDataReplay collected(native_data_config(), 1);
    auto core = std::make_unique<SessionEngine>(collected.config.account);
    auto runtime = std::make_unique<RecordedRuntime>(collected.config);
    std::vector<Event> events;
    for (const auto& i : native_data_inputs(32, true)) {
        const auto a = collected.append(i);
        const auto b = runtime->apply(
            i, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) {
                events.push_back(e);
                return core->apply(e);
            });
        CHECK(a.source_status == b.source_status && a.outputs == b.outputs);
        CHECK(core->digest() == collected.core->digest());
    }
    CHECK(collected.tape.status() == Status::capacity);
    CHECK(events.size() == collected.events.size());
    for (std::size_t n = 0; n < events.size(); ++n)
        CHECK(encode_event(events[n]).value.bytes == encode_event(collected.events[n]).value.bytes);
}
void recovery(const std::filesystem::path& dir) {
    const auto inputs = native_data_inputs(32, true);
    auto direct = replay(32, true);
    const auto path = dir / "source.journal";
    {
        auto j = SourceJournal::create(path, native_data_config());
        for (const auto& i : inputs)
            j->append(i);
    }
    auto source = SourceJournal::open(path);
    NativeDataReplay cold(source->config(), 32);
    std::uint64_t cursor{};
    while (const auto i = source->read(cursor))
        CHECK(cold.append(i.value).source_status == Status::ok);
    CHECK(cold.core->digest() == direct.core->digest());
    CHECK(nd::digest(cold.tape.frames()).value == nd::digest(direct.tape.frames()).value);
    CHECK(cold.tape.frames().size() == direct.tape.frames().size());
    for (std::size_t n = 0; n < cold.tape.frames().size(); ++n)
        CHECK(cold.tape.frames()[n] == direct.tape.frames()[n]);
    std::cout << "journals=" << dir << '\n';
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
        if (group == "stream")
            stream();
        else if (group == "source")
            source();
        else if (group == "parity")
            parity();
        else if (group == "labels")
            labels();
        else if (group == "resets")
            resets();
        else if (group == "cutoff")
            cutoff();
        else if (group == "capacity")
            capacity();
        else if (group == "codec")
            codec();
        else if (group == "provenance")
            provenance_test();
        else if (group == "observer")
            observer();
        else if (group == "fit")
            fit();
        else if (group == "invalid")
            invalid();
        else if (group == "recovery")
            recovery(dir);
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
