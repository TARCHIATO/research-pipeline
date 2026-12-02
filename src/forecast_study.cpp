#include "research/forecast_study.hpp"
#include "research/build.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace research::study {
namespace {
using Path = std::filesystem::path;
std::string digest(std::string_view s) {
    return provenance::hex(provenance::sha256(s));
}
struct Random {
    std::uint64_t state{};
    // SplitMix64, fixed-increment version; Vigna's public-domain reference.
    std::uint64_t next() noexcept {
        auto z = (state += UINT64_C(0x9e3779b97f4a7c15));
        z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
        z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
        return z ^ (z >> 31);
    }
};
std::string read(const Path& p, std::size_t max = 65536) {
    const auto size = std::filesystem::file_size(p);
    if (size > max)
        throw std::runtime_error("file capacity: " + p.string());
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!text.empty())
        f.read(text.data(), static_cast<std::streamsize>(text.size()));
    return text;
}
void write_new(const Path& p, std::string_view text) {
    const auto fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        throw std::runtime_error("exclusive create: " + p.string());
    std::size_t at{};
    while (at < text.size()) {
        const auto n = ::write(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ::close(fd);
            throw std::runtime_error("write: " + p.string());
        }
        at += static_cast<std::size_t>(n);
    }
    const auto sync = ::fsync(fd), close = ::close(fd);
    if (sync != 0 || close != 0)
        throw std::runtime_error("sync: " + p.string());
}
std::string file_digest(const Path& p) {
    provenance::Sha256 hash;
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("digest open: " + p.string());
    std::array<char, 8192> buffer{};
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        if (hash.update({reinterpret_cast<const std::uint8_t*>(buffer.data()), n}) != Status::ok)
            throw std::runtime_error("digest capacity");
    }
    if (!in.eof())
        throw std::runtime_error("digest read");
    return provenance::hex(hash.finish());
}
struct Protocol {
    std::size_t points{};
    std::string seed_hash;
};
std::string protocol_text(Protocol p) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "RPSTUDY001\nsource " << source_hash << "\ngenerator persistent_splitmix_v1\npoints "
      << p.points << "\nstep_ns 100000\nlatency_ns 200000\nhorizons_ns 500000 1000000\n"
      << "max_wait_ns 200000\nmax_quote_gap_ns 500000\nfeature_ttl_ns 1000000\n"
      << "split_ns 20000000000 40000000000 60000000000\nembargo_ns 2000000\nmodel_available_ns "
         "19000000000\n"
      << "tick_micro 100\nfee_per_side_micro 10\nflip_probability 1 16\nnoise_ticks "
         "1\nsignal_ticks 2\n"
      << "features imbalance spread_ticks event_ofi_over_depth log_depth\n"
      << "ridge 0.001\nminimum_rows 512\nminimum_bucket 128\nvariance_floor 1e-12\nmaximum_z 8\n"
      << "residual_buckets imbalance_negative imbalance_nonnegative\nquantiles 0.1 0.5 0.9\n"
      << "signal_test_mse_ratio_max 0.9\nnull_test_prediction_rms_over_target_rms_max 0.25\n"
      << "train_seeds 41217 41218 41219 41220\nvalidation_seeds 45569 45570\n"
      << "heldout_count 4\nheldout_seed_sha256 " << p.seed_hash << '\n';
    return s.str();
}
Protocol load_protocol(const Path& dir) {
    const auto text = read(dir / "protocol.txt");
    if (digest(text) != read(dir / "protocol.sha256"))
        throw std::runtime_error("protocol commitment");
    Protocol p{};
    std::istringstream s(text);
    std::string line;
    while (std::getline(s, line)) {
        if (line.starts_with("points ")) {
            std::istringstream v(line.substr(7));
            v >> p.points;
            if (!v || !v.eof())
                throw std::runtime_error("protocol points");
        }
        if (line.starts_with("heldout_seed_sha256 "))
            p.seed_hash = line.substr(20);
    }
    if (p.points < 1024 || p.points > 8192 || p.seed_hash.size() != 64 || protocol_text(p) != text)
        throw std::runtime_error("protocol format/source/design");
    return p;
}
std::string key(Family f, Duration h) {
    return std::string(f == Family::null_price ? "null" : "signal") + "_h" +
           std::to_string(h.value);
}
std::string cohort_name(Cohort c) {
    return c == Cohort::train ? "train" : c == Cohort::validation ? "validation" : "test";
}
struct Metric {
    std::uint64_t rows{}, absent{};
    double square{}, baseline{}, bias{}, oracle_square{}, mean_square{}, prediction_square{},
        target_square{}, loss10{}, loss50{}, loss90{};
    std::uint64_t covered{};
};
double pinball(double y, double q, double level) noexcept {
    const auto e = y - q;
    return e >= 0 ? level * e : (level - 1) * e;
}
std::string metric_header() {
    return "family,horizon,cohort,seed,rows,absent,mse,baseline_mse,bias,oracle_mse,mean_reference_"
           "mse,prediction_second_moment,target_second_moment,pinball10,pinball50,pinball90,"
           "coverage80\n";
}
void metric_line(std::ostream& s, Family f, Duration h, Cohort cohort, std::uint64_t seed,
                 const Metric& m) {
    const auto n = static_cast<double>(m.rows);
    if (m.rows == 0)
        throw std::runtime_error("no evaluated rows");
    s << (f == Family::null_price ? "null" : "signal") << ',' << h.value << ','
      << cohort_name(cohort) << ',' << seed << ',' << m.rows << ',' << m.absent << ','
      << m.square / n << ',' << m.baseline / n << ',' << m.bias / n << ',' << m.oracle_square / n
      << ',' << m.mean_square / n << ',' << m.prediction_square / n << ',' << m.target_square / n
      << ',' << m.loss10 / n << ',' << m.loss50 / n << ',' << m.loss90 / n << ','
      << static_cast<double>(m.covered) / n << '\n';
}
std::string data_header() {
    return "family,horizon,cohort,seed,slot,index,session,sequence,available,decision,bid,ask,bid_"
           "size,ask_size,snapshot,computed,valid_until,spread_ticks,ofi_event,ofi_cumulative,"
           "imbalance,label_status,entry,exit,entry_due,exit_due,mature_at,mid_change_twice,long_"
           "net,short_net,fold,exclusion,prediction_status,mean,variance,q10,q50,q90,pooled,"
           "support,oracle_mean\n";
}
Metric export_rows(std::ostream& s, const Trajectory& trajectory, Family family, Duration horizon,
                   Cohort cohort, std::uint64_t seed, std::size_t slot,
                   const learning::Model* model) {
    Metric metric;
    for (const auto& row : trajectory.rows) {
        const auto& req = row.request;
        const auto& f = req.features;
        const auto& q = f.quote;
        const auto membership = data::membership(row, configuration(horizon).split);
        const auto predicted = model ? learning::predict(*model, f, req.decision)
                                     : Result<learning::Prediction>{{}, Status::unavailable};
        const auto& prediction = predicted.value;
        const auto reference = oracle_mean(row, family);
        const auto index = [](std::size_t n) {
            return n == data::no_quote ? -1 : static_cast<std::int64_t>(n);
        };
        s << (family == Family::null_price ? "null" : "signal") << ',' << horizon.value << ','
          << cohort_name(cohort) << ',' << seed << ',' << slot << ',' << req.source_index << ','
          << q.stamp.identity.session << ',' << q.stamp.sequence << ',' << q.stamp.available.value
          << ',' << req.decision.value << ',' << q.bid.value << ',' << q.ask.value << ','
          << q.bid_size.value << ',' << q.ask_size.value << ',' << q.stamp.full_snapshot << ','
          << f.computed.value << ',' << f.valid_until.value << ',' << f.spread_ticks.value << ','
          << f.ofi_event.value << ',' << f.ofi_since_snapshot.value << ',' << f.imbalance << ','
          << static_cast<unsigned>(row.status) << ',' << index(row.entry_index) << ','
          << index(row.exit_index) << ',' << row.entry_due.value << ',' << row.exit_due.value << ','
          << row.mature_at.value << ',' << row.mid_change_twice << ',' << row.long_net.value << ','
          << row.short_net.value << ',' << static_cast<unsigned>(membership.fold) << ','
          << static_cast<unsigned>(membership.reason) << ','
          << static_cast<unsigned>(predicted.status) << ',' << prediction.mean << ','
          << prediction.variance << ',' << prediction.q10 << ',' << prediction.q50 << ','
          << prediction.q90 << ',' << prediction.pooled << ',' << prediction.support << ','
          << reference << '\n';
        if (!model || row.status != data::LabelStatus::mature)
            continue;
        if (!predicted) {
            ++metric.absent;
            continue;
        }
        const double y = static_cast<double>(row.mid_change_twice) / (2.0 * money_scale);
        const auto error = prediction.mean - y, constant_error = model->intercept - y;
        ++metric.rows;
        metric.square += error * error;
        metric.baseline += constant_error * constant_error;
        metric.bias += error;
        metric.oracle_square += (reference - y) * (reference - y);
        metric.mean_square += (prediction.mean - reference) * (prediction.mean - reference);
        metric.prediction_square += prediction.mean * prediction.mean;
        metric.target_square += y * y;
        metric.loss10 += pinball(y, prediction.q10, .1);
        metric.loss50 += pinball(y, prediction.q50, .5);
        metric.loss90 += pinball(y, prediction.q90, .9);
        metric.covered += y >= prediction.q10 && y <= prediction.q90;
    }
    return metric;
}
std::vector<data::LabelRow> train_rows(Family f, Duration h, std::size_t points,
                                       std::ostream& data) {
    std::vector<data::LabelRow> rows;
    rows.reserve(points * train_seeds.size());
    for (std::size_t i = 0; i < train_seeds.size(); ++i) {
        auto trajectory = generate(f, train_seeds[i], Cohort::train, i, points, h);
        (void)export_rows(data, trajectory, f, h, Cohort::train, train_seeds[i], i, nullptr);
        rows.insert(rows.end(), trajectory.rows.begin(), trajectory.rows.end());
    }
    return rows;
}
std::string freeze_header(const Path& dir) {
    return "RPFROZEN001\nsource " + std::string(source_hash) + "\nbuild " + build_contract_hash +
           "\nprotocol " + file_digest(dir / "protocol.txt") + "\n";
}
std::vector<std::string> frozen_files() {
    std::vector<std::string> files{"validation_metrics.csv"};
    for (const auto f : {Family::null_price, Family::persistent_signal})
        for (const auto h : horizons) {
            const auto name = key(f, h);
            files.push_back(name + ".model");
            files.push_back(name + "_train.csv");
            files.push_back(name + "_validation.csv");
        }
    return files;
}
std::string freeze_manifest(const Path& dir) {
    auto result = freeze_header(dir);
    for (const auto& name : frozen_files())
        result += file_digest(dir / name) + "  " + name + '\n';
    return result;
}
} // namespace

learning::TrainingConfig configuration(Duration h) noexcept {
    learning::TrainingConfig c{};
    c.split = {{20'000'000'000}, {40'000'000'000}, {60'000'000'000}, {2'000'000}};
    c.labels = {{200'000}, h, {200'000}, {500'000}, {10}};
    c.available = {19'000'000'000};
    c.version = h.value;
    c.tick = {100};
    return c;
}
Trajectory generate(Family family, std::uint64_t seed, Cohort cohort, std::size_t slot,
                    std::size_t points, Duration h) {
    if (seed == 0 || points < 32 || points > 8192 || slot >= 4 ||
        (family != Family::null_price && family != Family::persistent_signal) ||
        (cohort != Cohort::train && cohort != Cohort::validation && cohort != Cohort::heldout))
        throw std::runtime_error("trajectory configuration");
    const auto cfg = configuration(h);
    const std::uint64_t base = (cohort == Cohort::train        ? 1ULL
                                : cohort == Cohort::validation ? 21ULL
                                                               : 41ULL) *
                                   1'000'000'000 +
                               slot * 1'000'000'000;
    const auto session = 1 + static_cast<std::uint64_t>(cohort) * 10 + slot;
    Random signal{seed ^ UINT64_C(0x739cb275d4d3a82b)}, noise{seed ^ UINT64_C(0xd06481a6ce49f23d)};
    auto state = (signal.next() & 1) != 0 ? 1 : -1;
    std::int64_t mid = 100'000'000;
    const std::int64_t beta = family == Family::persistent_signal ? 200 : 0;
    data::FeatureEngine features({cfg.tick, {1'000'000}});
    Trajectory out;
    out.quotes.reserve(points);
    out.requests.reserve(points);
    out.rows.resize(points);
    for (std::size_t i = 0; i < points; ++i) {
        if (i != 0) {
            mid += beta * state + ((noise.next() & 1) != 0 ? 100 : -100);
            if ((signal.next() & 15) == 0)
                state = -state;
        }
        const Time t{base + static_cast<std::uint64_t>(i) * 100'000};
        Observation q{{{session, 1, 1},
                       static_cast<std::uint64_t>(i) + 1,
                       {t.value - 2},
                       t,
                       Quality::valid,
                       i == 0},
                      {mid - 100},
                      {mid + 100},
                      {100 + 60 * state},
                      {100 - 60 * state}};
        const auto f = features.observe(q, t);
        if (!f)
            throw std::runtime_error("generated features");
        out.quotes.push_back(q);
        out.requests.push_back({static_cast<std::uint64_t>(i) + 1, f.value, {t.value + 10}, i});
    }
    std::vector<data::QuoteMetadata> workspace(points);
    const auto done =
        data::make_labels(out.quotes, out.requests, cfg.labels,
                          {out.quotes.back().stamp.available.value + 10}, workspace, out.rows);
    if (!done)
        throw std::runtime_error("generated labels");
    return out;
}
double oracle_mean(const data::LabelRow& row, Family family) noexcept {
    if (family == Family::null_price || row.status != data::LabelStatus::mature)
        return 0;
    constexpr double rho = 0.875;
    const auto entry = row.entry_index - row.request.source_index;
    const auto steps = row.exit_index - row.entry_index;
    const auto direction = row.request.features.imbalance < 0 ? -1.0 : 1.0;
    return .0002 * direction * std::pow(rho, static_cast<double>(entry)) *
           (1 - std::pow(rho, static_cast<double>(steps))) / (1 - rho);
}
void prepare(const Path& dir, std::size_t points) {
    if (points < 1024 || points > 8192)
        throw std::runtime_error("points range");
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("new study directory required");
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::random_device random;
    std::array<std::uint64_t, 4> seeds{};
    for (std::size_t i = 0; i < seeds.size(); ++i) {
        do {
            seeds[i] = (static_cast<std::uint64_t>(random()) << 32) ^ random();
        } while (seeds[i] == 0 ||
                 std::find(train_seeds.begin(), train_seeds.end(), seeds[i]) != train_seeds.end() ||
                 std::find(validation_seeds.begin(), validation_seeds.end(), seeds[i]) !=
                     validation_seeds.end() ||
                 std::find(seeds.begin(), seeds.begin() + static_cast<std::ptrdiff_t>(i),
                           seeds[i]) != seeds.begin() + static_cast<std::ptrdiff_t>(i));
    }
    std::ostringstream secret;
    secret.imbue(std::locale::classic());
    secret << "RPRESERVE001\n";
    for (const auto seed : seeds)
        secret << seed << '\n';
    const auto seed_text = secret.str();
    const Protocol p{points, digest(seed_text)};
    const auto text = protocol_text(p);
    write_new(dir / "reserved.seeds", seed_text);
    std::filesystem::permissions(dir / "reserved.seeds", std::filesystem::perms::owner_read);
    write_new(dir / "protocol.txt", text);
    write_new(dir / "protocol.sha256", digest(text));
    write_new(dir / "prepared.ok", digest(text));
}
void freeze(const Path& dir) {
    const auto protocol = load_protocol(dir);
    if (read(dir / "prepared.ok") != file_digest(dir / "protocol.txt"))
        throw std::runtime_error("prepare marker");
    write_new(dir / "fit_started.ok", file_digest(dir / "protocol.txt"));
    std::ostringstream metrics;
    metrics.imbue(std::locale::classic());
    metrics << std::setprecision(17) << metric_header();
    for (const auto family : {Family::null_price, Family::persistent_signal})
        for (const auto h : horizons) {
            std::ostringstream train, validation;
            train.imbue(std::locale::classic());
            validation.imbue(std::locale::classic());
            train << std::setprecision(17) << data_header();
            validation << std::setprecision(17) << data_header();
            const auto rows = train_rows(family, h, protocol.points, train);
            const auto model = learning::fit(rows, configuration(h));
            if (!model)
                throw std::runtime_error("study fit");
            for (std::size_t i = 0; i < validation_seeds.size(); ++i) {
                const auto trajectory = generate(family, validation_seeds[i], Cohort::validation, i,
                                                 protocol.points, h);
                const auto metric =
                    export_rows(validation, trajectory, family, h, Cohort::validation,
                                validation_seeds[i], i, &model.value);
                metric_line(metrics, family, h, Cohort::validation, validation_seeds[i], metric);
            }
            const auto name = key(family, h);
            write_new(dir / (name + ".model"), learning::encode_model(model.value));
            write_new(dir / (name + "_train.csv"), train.str());
            write_new(dir / (name + "_validation.csv"), validation.str());
        }
    write_new(dir / "validation_metrics.csv", metrics.str());
    const auto manifest = freeze_manifest(dir);
    write_new(dir / "freeze.manifest", manifest);
    write_new(dir / "frozen.ok", digest(manifest));
}
void evaluate(const Path& dir) {
    const auto protocol = load_protocol(dir);
    const auto manifest = read(dir / "freeze.manifest");
    if (digest(manifest) != read(dir / "frozen.ok") || manifest != freeze_manifest(dir))
        throw std::runtime_error("frozen inputs/model/build modified");
    // Single-use open marker precedes the first read of the reserved seeds.
    // Failure after this point consumes this study's holdout, not its results.
    write_new(dir / "test_opened.ok", digest(manifest));
    const auto seed_text = read(dir / "reserved.seeds");
    if (digest(seed_text) != protocol.seed_hash)
        throw std::runtime_error("heldout commitment");
    std::istringstream seeds_in(seed_text);
    seeds_in.imbue(std::locale::classic());
    std::string magic;
    std::getline(seeds_in, magic);
    std::array<std::uint64_t, 4> seeds{};
    for (auto& seed : seeds)
        seeds_in >> seed;
    if (!seeds_in || magic != "RPRESERVE001")
        throw std::runtime_error("reserved seeds format");
    seeds_in >> std::ws;
    if (!seeds_in.eof())
        throw std::runtime_error("reserved seeds suffix");
    for (std::size_t i = 0; i < seeds.size(); ++i)
        if (seeds[i] == 0 ||
            std::find(train_seeds.begin(), train_seeds.end(), seeds[i]) != train_seeds.end() ||
            std::find(validation_seeds.begin(), validation_seeds.end(), seeds[i]) !=
                validation_seeds.end() ||
            std::find(seeds.begin(), seeds.begin() + static_cast<std::ptrdiff_t>(i), seeds[i]) !=
                seeds.begin() + static_cast<std::ptrdiff_t>(i))
            throw std::runtime_error("reserved seeds overlap");
    std::ostringstream metrics;
    metrics.imbue(std::locale::classic());
    metrics << std::setprecision(17) << metric_header();
    std::string dataset_hashes;
    bool accepted = true;
    for (const auto family : {Family::null_price, Family::persistent_signal})
        for (const auto h : horizons) {
            const auto name = key(family, h);
            const auto model = learning::decode_model(read(dir / (name + ".model")));
            if (!model)
                throw std::runtime_error("frozen model format");
            std::ostringstream data;
            data.imbue(std::locale::classic());
            data << std::setprecision(17) << data_header();
            double squared{}, baseline{}, prediction_square{}, target_square{};
            std::uint64_t total{}, absent{};
            for (std::size_t i = 0; i < seeds.size(); ++i) {
                const auto trajectory =
                    generate(family, seeds[i], Cohort::heldout, i, protocol.points, h);
                const auto metric = export_rows(data, trajectory, family, h, Cohort::heldout,
                                                seeds[i], i, &model.value);
                metric_line(metrics, family, h, Cohort::heldout, seeds[i], metric);
                squared += metric.square;
                baseline += metric.baseline;
                prediction_square += metric.prediction_square;
                target_square += metric.target_square;
                total += metric.rows;
                absent += metric.absent;
            }
            accepted = accepted && total > 0 && absent == 0 &&
                       (family == Family::persistent_signal
                            ? squared <= .9 * baseline
                            : prediction_square <= .25 * .25 * target_square);
            write_new(dir / (name + "_test.csv"), data.str());
            dataset_hashes += file_digest(dir / (name + "_test.csv")) + "  " + name + "_test.csv\n";
        }
    write_new(dir / "test_metrics.csv", metrics.str());
    write_new(dir / "acceptance.json",
              std::string("{\"synthetic_only\":true,\"predeclared_checks_passed\":") +
                  (accepted ? "true" : "false") +
                  ",\"holdout_consumed\":true,\"models_refit_during_evaluation\":false}\n");
    const auto result = std::string("RPEVALUATED001\nfreeze ") + digest(manifest) + "\nmetrics " +
                        file_digest(dir / "test_metrics.csv") + "\nacceptance " +
                        file_digest(dir / "acceptance.json") + "\naccepted " +
                        (accepted ? "1" : "0") + '\n' + dataset_hashes;
    write_new(dir / "evaluation.manifest", result);
    write_new(dir / "evaluated.ok", digest(result));
}
} // namespace research::study
