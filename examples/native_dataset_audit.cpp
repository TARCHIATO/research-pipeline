#include "../scenarios/native_dataset_fixture.hpp"
#include "research/build.hpp"
#include <charconv>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
using namespace research;
using namespace research::qualification;
namespace nd = research::native_dataset;
namespace {
provenance::Digest file_hash(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("open hash");
    provenance::Sha256 hash;
    std::array<std::uint8_t, 8192> bytes{};
    while (in) {
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        if (hash.update({bytes.data(), n}) != Status::ok)
            throw std::runtime_error("hash overflow");
    }
    if (!in.eof())
        throw std::runtime_error("read hash");
    return hash.finish();
}
template <class T> T integer(const char* text) {
    const std::string_view value(text);
    T number{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
        throw std::runtime_error("invalid integer argument");
    return number;
}
void required(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
std::ofstream output(const std::filesystem::path& p) {
    std::ofstream o(p, std::ios::binary);
    o.imbue(std::locale::classic());
    o << std::setprecision(17);
    o.exceptions(std::ios::failbit | std::ios::badbit);
    return o;
}
void frame_csv(std::ostream& o, std::span<const nd::Frame> frames) {
    o << "id,source,account,segment,snapshot_source,session,generation,instrument,quote_sequence,"
         "exchange,available,account_snapshot,reset,bid,ask,bid_size,ask_size,computed,valid_until,"
         "spread,spread_ticks,ofi,ofi_cumulative,imbalance,known,status\n";
    for (std::size_t n = 0; n < frames.size(); ++n) {
        const auto& f = frames[n];
        const auto& s = f.features;
        const auto& q = s.quote;
        o << n + 1 << ',' << f.source_sequence << ',' << f.account_event << ',' << f.segment << ','
          << f.snapshot_source << ',' << q.stamp.identity.session << ','
          << q.stamp.identity.generation << ',' << q.stamp.identity.instrument << ','
          << q.stamp.sequence << ',' << q.stamp.exchange.value << ',' << q.stamp.available.value
          << ',' << f.account_basis.full_snapshot << ',' << q.stamp.full_snapshot << ','
          << q.bid.value << ',' << q.ask.value << ',' << q.bid_size.value << ',' << q.ask_size.value
          << ',' << s.computed.value << ',' << s.valid_until.value << ',' << s.spread.value << ','
          << s.spread_ticks.value << ',' << s.ofi_event.value << ',' << s.ofi_since_snapshot.value
          << ',' << s.imbalance << ',' << s.imbalance_known << ',' << unsigned(s.status) << '\n';
    }
}
void row_csv(std::ostream& o, std::span<const data::LabelRow> rows) {
    o << "id,status,basis,entry,exit,entry_due,exit_due,mature_at,mid_change_twice,long_net,short_"
         "net\n";
    for (const auto& x : rows)
        o << x.request.id << ',' << unsigned(x.status) << ',' << x.basis_index << ','
          << x.entry_index << ',' << x.exit_index << ',' << x.entry_due.value << ','
          << x.exit_due.value << ',' << x.mature_at.value << ',' << x.mid_change_twice << ','
          << x.long_net.value << ',' << x.short_net.value << '\n';
}
void export_source(const std::filesystem::path& source_path, const std::filesystem::path& dir,
                   Time cutoff, data::LabelConfig labels, std::size_t capacity) {
    required(!std::filesystem::exists(dir), "new output directory required");
    required(capacity > 0 && capacity <= 1000000, "frame capacity outside [1,1000000]");
    required(labels.horizon.value > 0 && labels.max_quote_gap.value > 0 &&
                 labels.fee_per_side.value >= 0,
             "invalid label configuration");
    auto source = SourceJournal::open(source_path);
    const auto& c = source->config();
    required(c.account.tracking.mode == Mode::directional, "directional dataset only");
    std::filesystem::create_directories(dir);
    auto account = DurableSession::create(dir / "account.journal", c.account);
    auto runtime = std::make_unique<RecordedRuntime>(c);
    std::vector<nd::Frame> storage(capacity);
    nd::Tape tape(c.account.identity, {c.native.bridge.tick_size, c.account.forecast.ttl}, storage);
    std::uint64_t cursor{}, inputs{};
    while (const auto i = source->read(cursor)) {
        if (i.value.available.value > cutoff.value)
            break;
        const auto out = runtime->apply_observed(
            i.value, [&]() -> const SessionEngine& { return account->engine(); },
            [&](const Event& e) { return account->append(e).outcome; }, tape);
        (void)out;
        ++inputs;
        required(tape.status() == Status::ok, "dataset observer fault");
    }
    NativeLabels l(tape.frames().size());
    const auto made = l.make(tape.frames(), cutoff, labels);
    required(static_cast<bool>(made), "label build rejected");
    auto binary = output(dir / "frames.bin");
    for (const auto& f : tape.frames()) {
        const auto b = nd::encode(f);
        required(static_cast<bool>(b), "frame encode");
        binary.write(reinterpret_cast<const char*>(b.value.bytes.data()),
                     static_cast<std::streamsize>(b.value.size));
    }
    binary.close();
    auto csv = output(dir / "frames.csv");
    frame_csv(csv, tape.frames());
    csv.close();
    csv = output(dir / "labels.csv");
    row_csv(csv, l.rows);
    csv.close();
    const auto cfg = encode_source_config(c);
    required(static_cast<bool>(cfg), "source config encode");
    provenance::Sha256 ch;
    required(ch.update({reinterpret_cast<const std::uint8_t*>(cfg.value.bytes.data()),
                        cfg.value.size}) == Status::ok,
             "config hash");
    const auto hash = nd::digest(tape.frames());
    required(static_cast<bool>(hash), "frame hash");
    std::size_t mature{}, discontinuities{};
    for (const auto& row : l.rows) {
        mature += row.status == data::LabelStatus::mature;
        discontinuities += row.status == data::LabelStatus::discontinuity;
    }
    auto m = output(dir / "metadata.json");
    m << "{\"schema\":1,\"feature_contract_sha256\":\""
      << provenance::hex(provenance::sha256(native_features::contract)) << "\",\"source_hash\":\""
      << source_hash << "\",\"source_file_sha256\":\"" << provenance::hex(file_hash(source_path))
      << "\",\"source_config_sha256\":\"" << provenance::hex(ch.finish())
      << "\",\"frames_sha256\":\"" << provenance::hex(hash.value)
      << "\",\"frames\":" << tape.frames().size() << ",\"frame_bytes\":222,\"inputs\":" << inputs
      << ",\"events\":" << account->engine().sequence()
      << ",\"digest\":" << account->engine().digest() << ",\"cutoff\":" << cutoff.value
      << ",\"capacity\":" << capacity << ",\"tick\":" << c.native.bridge.tick_size.value
      << ",\"ttl\":" << c.account.forecast.ttl.value << ",\"latency\":" << labels.latency.value
      << ",\"horizon\":" << labels.horizon.value << ",\"max_wait\":" << labels.max_wait.value
      << ",\"max_quote_gap\":" << labels.max_quote_gap.value
      << ",\"fee_per_side\":" << labels.fee_per_side.value << ",\"mature\":" << mature
      << ",\"discontinuities\":" << discontinuities
      << ",\"source_has_model\":" << (c.forecast.enabled ? "true" : "false")
      << ",\"market_qualification\":false,\"G2_closed\":false}\n";
}
void demo(const std::filesystem::path& dir) {
    required(!std::filesystem::exists(dir), "new demo directory required");
    std::filesystem::create_directories(dir);
    const auto c = native_data_config();
    const auto inputs = native_data_inputs();
    {
        auto source = SourceJournal::create(dir / "public.source", c);
        for (const auto& i : inputs)
            source->append(i);
    }
    export_source(dir / "public.source", dir / "dataset", {UINT64_MAX}, native_label_config(), 512);
    NativeDataReplay train(c, 512);
    for (const auto& i : inputs)
        (void)train.append(i);
    NativeLabels l(512);
    required(static_cast<bool>(l.make(train.tape.frames(), {UINT64_MAX})), "demo labels");
    learning::TrainingConfig tc{};
    tc.tick = {10000};
    tc.labels = native_label_config();
    tc.split = {{2100000000}, {2200000000}, {2300000000}, {0}};
    tc.available = {2000000000};
    tc.minimum_rows = 128;
    tc.minimum_bucket = 16;
    tc.version = 48;
    const auto model = learning::fit(l.rows, tc);
    required(static_cast<bool>(model), "public native fit");
    const auto artifact = learning::encode_model(model.value);
    required(artifact.size() <= native_forecast::maximum_model_bytes, "model size");
    auto file = output(dir / "fitted.model");
    file << artifact;
    file.close();
    auto cfg = c;
    cfg.account.published_forecast = {
        true,    false, 81, 48, 16, provenance::sha256(artifact), tc.available, tc.labels.latency,
        tc.tick, true};
    cfg.forecast.enabled = true;
    cfg.forecast.model_size = static_cast<std::uint16_t>(artifact.size());
    std::copy(artifact.begin(), artifact.end(), cfg.forecast.model.begin());
    auto live = DurableRecordedRuntime::create(dir / "live.source", dir / "live.account", cfg);
    NativeDataReplay observed(cfg, 64);
    auto predictions = output(dir / "publications.csv");
    predictions << "source,account,basis,available,valid_until,mean,variance,q10,q50,q90,support,"
                   "origin,reset,imbalance,spread_ticks,ofi,depth\n";
    for (const auto& i : native_data_inputs(64, false, {3000000000})) {
        (void)live->append(i);
        (void)observed.append(i);
        const auto* state = live->forecast_state();
        required(state != nullptr, "live forecast state");
        required(state->features == observed.tape.state().features, "train/live feature parity");
        if (i.kind != SourceKind::batch)
            continue;
        const auto& f = state->publication;
        const auto& s = state->features;
        required(f.origin == ForecastOrigin::learned, "native learned publication");
        predictions << i.sequence << ',' << live->engine().sequence() - 1 << ',' << f.based_on_event
                    << ',' << f.available.value << ',' << f.valid_until.value << ',' << f.mean
                    << ',' << f.residual_second_moment << ',' << f.q10 << ',' << f.q50 << ','
                    << f.q90 << ',' << f.support << ',' << unsigned(f.origin) << ','
                    << state->feature_reset << ',' << s.imbalance << ',' << s.spread_ticks.value
                    << ',' << s.ofi_event.value << ','
                    << s.quote.bid_size.value + s.quote.ask_size.value << '\n';
    }
    predictions.close();
    auto m = output(dir / "fit.json");
    m << "{\"source_hash\":\"" << source_hash << "\",\"model_sha256\":\""
      << provenance::hex(provenance::sha256(artifact)) << "\",\"training_frames_sha256\":\""
      << provenance::hex(nd::digest(train.tape.frames()).value)
      << "\",\"training_rows\":" << model.value.normalizer.count
      << ",\"live_publications\":64,\"live_digest\":" << live->engine().digest()
      << ",\"live_events\":" << live->engine().sequence()
      << ",\"fixture_only\":true,\"validation_or_test_used\":false,\"G2_closed\":false}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "demo") {
            demo(argv[2]);
            return 0;
        }
        if (argc == 11 && std::string(argv[1]) == "export") {
            data::LabelConfig c{{integer<std::uint64_t>(argv[5])},
                                {integer<std::uint64_t>(argv[6])},
                                {integer<std::uint64_t>(argv[7])},
                                {integer<std::uint64_t>(argv[8])},
                                {integer<std::int64_t>(argv[9])}};
            export_source(argv[2], argv[3], {integer<std::uint64_t>(argv[4])}, c,
                          integer<std::size_t>(argv[10]));
            return 0;
        }
        std::cerr << "demo NEW_DIR | export SOURCE NEW_DIR CUTOFF LATENCY HORIZON MAX_WAIT MAX_GAP "
                     "FEE CAPACITY\n";
        return 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
