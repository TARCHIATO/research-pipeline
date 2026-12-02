#include "research/economic_study.hpp"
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
namespace research::economic {
namespace {
using Path = std::filesystem::path;
std::string hash(std::string_view x) {
    return provenance::hex(provenance::sha256(x));
}
std::string read(const Path& p, std::size_t limit = 65536) {
    const auto n = std::filesystem::file_size(p);
    if (n > limit)
        throw std::runtime_error("file capacity");
    std::string x(static_cast<std::size_t>(n), '\0');
    std::ifstream in(p, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    if (n)
        in.read(x.data(), static_cast<std::streamsize>(n));
    return x;
}
std::string file_hash(const Path& p) {
    provenance::Sha256 h;
    std::ifstream in(p, std::ios::binary);
    if (!in)
        throw std::runtime_error("file hash open");
    std::array<char, 8192> buffer{};
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (h.update({reinterpret_cast<const std::uint8_t*>(buffer.data()),
                      static_cast<std::size_t>(in.gcount())}) != Status::ok)
            throw std::runtime_error("hash capacity");
    }
    if (!in.eof())
        throw std::runtime_error("hash IO");
    return provenance::hex(h.finish());
}
void write_new(const Path& p, std::string_view x) {
    const auto fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        throw std::runtime_error("exclusive create " + p.string());
    std::size_t at{};
    while (at < x.size()) {
        auto n = ::write(fd, x.data() + at, x.size() - at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ::close(fd);
            throw std::runtime_error("write");
        }
        at += static_cast<std::size_t>(n);
    }
    auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("file sync");
}
std::ofstream csv_file(const Path& p) {
    // Reserve the path exclusively before opening a stream. Single-process,
    // owner-only study workflow; not an adversarial access-control boundary.
    write_new(p, "");
    std::ofstream s(p, std::ios::binary);
    s.exceptions(std::ios::badbit | std::ios::failbit);
    s.imbue(std::locale::classic());
    s << std::setprecision(17);
    return s;
}
void sync_csv(std::ofstream& s, const Path& p) {
    s.flush();
    s.close();
    auto fd = ::open(p.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("sync CSV open");
    auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("sync CSV");
}
std::vector<std::uint64_t> seed_file(std::string_view text) {
    std::istringstream s{std::string(text)};
    s.imbue(std::locale::classic());
    std::string magic;
    std::getline(s, magic);
    if (magic != "RPRESERVE001" && magic != "RPECONSEEDS001")
        throw std::runtime_error("seed format");
    std::vector<std::uint64_t> values;
    std::uint64_t seed{};
    while (s >> seed) {
        if (!seed || std::find(values.begin(), values.end(), seed) != values.end())
            throw std::runtime_error("seed duplicate");
        values.push_back(seed);
    }
    if (!s.eof() || values.empty())
        throw std::runtime_error("seed suffix");
    return values;
}
struct Protocol {
    std::size_t points{};
    std::string seed_hash, excluded_hash;
};
std::string text(Protocol p) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "RPECON001\nsource " << source_hash << "\npoints " << p.points
      << "\ngenerator persistent_splitmix_v1\nstep_ns 100000\nhorizons_ns 500000 "
         "1000000\nlatencies_ns 100000 200000 500000\nfees_micro 10 100 300\n"
      << "policies learned zero_reference\ntrain_seeds 41217 41218 41219 41220\nvalidation_seeds "
         "45569 45570\nheldout_count 8\n"
      << "ridge 0.001\nminimum_bucket 1000000\nfeature_ttl_ns 1000000\nrisk_aversion "
         "200\ninitial_cash_micro 1000000000\nposition_limit 8\nnotional_limit_micro "
         "800000000\nparticipation 0.1\nchild_limit 4\nshort_limit 8\nstress_ppm "
         "10000\ndrawdown_limit_micro 5000000\n"
      << "venue current_touch_full_ioc_equal_latency_order_first\nterminal "
         "no_forced_fill_touch_mark_with_closing_fee\nprimary "
         "signal_h1000000_l200000_fee10\nprimary_diagnostics "
         "positive_mean_at_least_6_of_8_wins_null_nonpositive_mean\n"
      << "calibration empirical_bias_mse_pinball10_50_90_coverage80\nannualization "
         "none\nheldout_seed_sha256 "
      << p.seed_hash << "\nexcluded_seeds_sha256 " << p.excluded_hash << '\n';
    return s.str();
}
Protocol load(const Path& dir) {
    auto x = read(dir / "protocol.txt");
    if (hash(x) != read(dir / "protocol.sha256"))
        throw std::runtime_error("protocol hash");
    Protocol p{};
    std::istringstream in(x);
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("points ")) {
            std::istringstream n(line.substr(7));
            n >> p.points;
            if (!n || !n.eof())
                throw std::runtime_error("points");
        }
        if (line.starts_with("heldout_seed_sha256 "))
            p.seed_hash = line.substr(20);
        if (line.starts_with("excluded_seeds_sha256 "))
            p.excluded_hash = line.substr(22);
    }
    if (p.points < 1024 || p.points > 4096 || p.seed_hash.size() != 64 ||
        p.excluded_hash.size() != 64 || text(p) != x)
        throw std::runtime_error("protocol design/source");
    if (file_hash(dir / "excluded.seeds") != p.excluded_hash)
        throw std::runtime_error("exclusion commitment");
    return p;
}
std::string key(study::Family f, Duration h, Duration l) {
    return std::string(f == study::Family::null_price ? "null" : "signal") + "_h" +
           std::to_string(h.value) + "_l" + std::to_string(l.value);
}
std::string role(Policy p) {
    return p == Policy::learned ? "learned" : "zero";
}
std::string freeze_manifest(const Path& dir) {
    std::string out = std::string("RPECONFROZEN001\nsource ") + source_hash + "\nbuild " +
                      build_contract_hash + "\nprotocol " + file_hash(dir / "protocol.txt") + '\n';
    for (auto f : {study::Family::null_price, study::Family::persistent_signal})
        for (auto h : study::horizons)
            for (auto l : latencies) {
                auto name = key(f, h, l) + ".model";
                out += file_hash(dir / name) + "  " + name + '\n';
            }
    out += file_hash(dir / "validation_metrics.csv") + "  validation_metrics.csv\n";
    return out;
}
struct Calibration {
    std::uint64_t n{}, absent{}, covered{};
    double squared{}, baseline{}, bias{}, p10{}, p50{}, p90{};
};
double pinball(double y, double q, double a) {
    auto e = y - q;
    return e >= 0 ? a * e : (a - 1) * e;
}
Calibration calibrate(const study::Trajectory& t, const learning::Model& m) {
    Calibration c;
    for (const auto& r : t.rows) {
        if (r.status != data::LabelStatus::mature)
            continue;
        const auto p = learning::predict(m, r.request.features, r.request.decision);
        if (!p) {
            ++c.absent;
            continue;
        }
        const auto y = static_cast<double>(r.mid_change_twice) / (2 * money_scale),
                   e = p.value.mean - y;
        ++c.n;
        c.squared += e * e;
        c.baseline += (m.intercept - y) * (m.intercept - y);
        c.bias += e;
        c.p10 += pinball(y, p.value.q10, .1);
        c.p50 += pinball(y, p.value.q50, .5);
        c.p90 += pinball(y, p.value.q90, .9);
        c.covered += y >= p.value.q10 && y <= p.value.q90;
    }
    return c;
}
void calibration_header(std::ostream& s) {
    s << "model,seed,rows,absent,mse,baseline_mse,bias,pinball10,pinball50,pinball90,coverage80\n";
}
void calibration_line(std::ostream& s, std::string_view name, std::uint64_t seed,
                      const Calibration& c) {
    if (!c.n)
        throw std::runtime_error("no mature calibration rows");
    auto n = static_cast<double>(c.n);
    s << name << ',' << seed << ',' << c.n << ',' << c.absent << ',' << c.squared / n << ','
      << c.baseline / n << ',' << c.bias / n << ',' << c.p10 / n << ',' << c.p50 / n << ','
      << c.p90 / n << ',' << static_cast<double>(c.covered) / n << '\n';
}
void trace_header(std::ostream& s) {
    s << "case,seed,policy,index,available,bid,ask,bid_size,ask_size,mean,second_moment,q10,q50,"
         "q90,origin,target,suggested,position,pending_buy,pending_sell,cash,fees,closing_fee,"
         "equity,drawdown,inventory_ns,submits,fills,cancel_replies,events,digest\n";
}
void trace_line(std::ostream& s, std::string_view name, std::uint64_t seed, Policy p,
                const Row& r) {
    const auto& q = r.quote;
    const auto& f = r.forecast;
    const auto& a = r.account;
    s << name << ',' << seed << ',' << role(p) << ',' << r.index << ',' << q.stamp.available.value
      << ',' << q.bid.value << ',' << q.ask.value << ',' << q.bid_size.value << ','
      << q.ask_size.value << ',' << f.mean << ',' << f.residual_second_moment << ',' << f.q10 << ','
      << f.q50 << ',' << f.q90 << ',' << static_cast<unsigned>(f.origin) << ',' << r.target.value
      << ',' << r.suggested.value << ',' << a.position.value << ',' << a.pending_buy.value << ','
      << a.pending_sell.value << ',' << a.cash.value << ',' << a.fees.value << ','
      << r.closing_fee_reserve.value << ',' << r.equity.value << ',' << r.drawdown.value << ','
      << r.absolute_inventory_ns << ',' << r.submits << ',' << r.fills << ',' << r.cancel_replies
      << ',' << r.events << ',' << r.digest << '\n';
}
void summary_header(std::ostream& s) {
    s << "case,seed,policy,observations,events,submits,fills,turnover,cancel_replies,inventory_ns,"
         "rejected_intents,cash,fees,equity,pnl,max_drawdown,closing_fee,gross_mid_pnl,spread_cost,"
         "position,pending_buy,pending_sell,digest\n";
}
void summary_line(std::ostream& s, std::string_view name, std::uint64_t seed, Policy p,
                  const Summary& a) {
    s << name << ',' << seed << ',' << role(p) << ',' << a.observations << ',' << a.events << ','
      << a.submits << ',' << a.fills << ',' << a.turnover << ',' << a.cancel_replies << ','
      << a.absolute_inventory_ns << ',' << a.rejected_intents << ',' << a.cash.value << ','
      << a.fees.value << ',' << a.equity.value << ',' << a.pnl.value << ',' << a.max_drawdown.value
      << ',' << a.closing_fee_reserve.value << ',' << a.gross_mid_pnl.value << ','
      << a.spread_cost.value << ',' << a.position.value << ',' << a.pending_buy.value << ','
      << a.pending_sell.value << ',' << a.digest << '\n';
}
} // namespace
learning::TrainingConfig training_config(Duration h, Duration l) noexcept {
    auto c = study::configuration(h);
    c.labels.latency = l;
    c.minimum_bucket = 1000000;
    c.version = h.value * 16 + l.value;
    return c;
}
study::Trajectory trajectory(study::Family f, std::uint64_t seed, study::Cohort cohort,
                             std::size_t slot, std::size_t n, Duration h, Duration l) {
    auto t = study::generate(f, seed, cohort, slot, n, h);
    std::vector<data::QuoteMetadata> workspace(n);
    auto result =
        data::make_labels(t.quotes, t.requests, training_config(h, l).labels,
                          {t.quotes.back().stamp.available.value + 10}, workspace, t.rows);
    if (!result)
        throw std::runtime_error("economic labels");
    return t;
}
void prepare(const Path& dir, std::size_t points, const Path& previous) {
    if (points < 1024 || points > 4096)
        throw std::invalid_argument("economic points");
    const auto exclusions = read(previous);
    auto forbidden = seed_file(exclusions);
    forbidden.insert(forbidden.end(), study::train_seeds.begin(), study::train_seeds.end());
    forbidden.insert(forbidden.end(), study::validation_seeds.begin(),
                     study::validation_seeds.end());
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("new study directory required");
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    std::random_device random;
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "RPECONSEEDS001\n";
    for (unsigned i = 0; i < 8; ++i) {
        std::uint64_t seed{};
        do {
            seed = (static_cast<std::uint64_t>(random()) << 32) ^ random();
        } while (!seed || std::find(forbidden.begin(), forbidden.end(), seed) != forbidden.end());
        forbidden.push_back(seed);
        s << seed << '\n';
    }
    auto seeds = s.str();
    auto p = Protocol{points, hash(seeds), hash(exclusions)};
    auto protocol = text(p);
    write_new(dir / "excluded.seeds", exclusions);
    write_new(dir / "reserved.seeds", seeds);
    std::filesystem::permissions(dir / "reserved.seeds", std::filesystem::perms::owner_read);
    write_new(dir / "protocol.txt", protocol);
    write_new(dir / "protocol.sha256", hash(protocol));
    write_new(dir / "prepared.ok", hash(protocol));
}
void freeze(const Path& dir) {
    const auto p = load(dir);
    if (read(dir / "prepared.ok") != file_hash(dir / "protocol.txt"))
        throw std::runtime_error("prepare marker");
    write_new(dir / "fit_started.ok", file_hash(dir / "protocol.txt"));
    auto path = dir / "validation_metrics.csv";
    auto metrics = csv_file(path);
    calibration_header(metrics);
    for (auto f : {study::Family::null_price, study::Family::persistent_signal})
        for (auto h : study::horizons)
            for (auto l : latencies) {
                std::vector<data::LabelRow> rows;
                for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
                    auto t = trajectory(f, study::train_seeds[i], study::Cohort::train, i, p.points,
                                        h, l);
                    rows.insert(rows.end(), t.rows.begin(), t.rows.end());
                }
                auto model = learning::fit(rows, training_config(h, l));
                if (!model)
                    throw std::runtime_error("economic fit");
                auto name = key(f, h, l);
                write_new(dir / (name + ".model"), learning::encode_model(model.value));
                for (std::size_t i = 0; i < study::validation_seeds.size(); ++i) {
                    auto t = trajectory(f, study::validation_seeds[i], study::Cohort::validation, i,
                                        p.points, h, l);
                    calibration_line(metrics, name, study::validation_seeds[i],
                                     calibrate(t, model.value));
                }
            }
    sync_csv(metrics, path);
    auto manifest = freeze_manifest(dir);
    write_new(dir / "freeze.manifest", manifest);
    write_new(dir / "frozen.ok", hash(manifest));
}
void evaluate(const Path& dir) {
    auto p = load(dir);
    auto manifest = read(dir / "freeze.manifest");
    if (hash(manifest) != read(dir / "frozen.ok") || manifest != freeze_manifest(dir))
        throw std::runtime_error("frozen model/build modified");
    write_new(dir / "test_opened.ok", hash(manifest));
    auto secret = read(dir / "reserved.seeds");
    if (hash(secret) != p.seed_hash)
        throw std::runtime_error("reserved commitment");
    auto seeds = seed_file(secret), forbidden = seed_file(read(dir / "excluded.seeds"));
    forbidden.insert(forbidden.end(), study::train_seeds.begin(), study::train_seeds.end());
    forbidden.insert(forbidden.end(), study::validation_seeds.begin(),
                     study::validation_seeds.end());
    if (seeds.size() != 8)
        throw std::runtime_error("eight heldout seeds required");
    for (auto seed : seeds)
        if (std::find(forbidden.begin(), forbidden.end(), seed) != forbidden.end())
            throw std::runtime_error("seed overlap");
    auto trace_path = dir / "trace.csv", summary_path = dir / "summary.csv",
         calibration_path = dir / "calibration.csv";
    auto trace = csv_file(trace_path), summary = csv_file(summary_path),
         calibration = csv_file(calibration_path);
    trace_header(trace);
    summary_header(summary);
    calibration_header(calibration);
    std::int64_t primary_signal{}, primary_null{};
    unsigned positive{};
    std::uint64_t total_rows{}, sessions{};
    for (auto f : {study::Family::null_price, study::Family::persistent_signal})
        for (auto h : study::horizons)
            for (auto l : latencies) {
                auto name = key(f, h, l), artifact = read(dir / (name + ".model"));
                auto model = learning::decode_model(artifact);
                if (!model)
                    throw std::runtime_error("model decode");
                for (auto seed : seeds) {
                    auto t = trajectory(f, seed, study::Cohort::heldout, 0, p.points, h, l);
                    calibration_line(calibration, name, seed, calibrate(t, model.value));
                    for (auto fee : fees)
                        for (auto policy : {Policy::learned, Policy::zero_reference}) {
                            auto case_name = name + "_fee" + std::to_string(fee.value);
                            Runner runner(artifact, {l, h, fee, policy, p.points});
                            Row last{};
                            for (auto q : t.quotes) {
                                last = runner.step(q);
                                trace_line(trace, case_name, seed, policy, last);
                                ++total_rows;
                            }
                            auto result = runner.summary(last);
                            summary_line(summary, case_name, seed, policy, result);
                            ++sessions;
                            if (policy == Policy::zero_reference &&
                                (result.pnl.value != 0 || result.turnover != 0))
                                throw std::runtime_error("zero alpha control traded");
                            if (h.value == 1000000 && l.value == 200000 && fee.value == 10 &&
                                policy == Policy::learned) {
                                if (f == study::Family::persistent_signal) {
                                    primary_signal += result.pnl.value;
                                    positive += result.pnl.value > 0;
                                } else
                                    primary_null += result.pnl.value;
                            }
                        }
                }
            }
    sync_csv(trace, trace_path);
    sync_csv(summary, summary_path);
    sync_csv(calibration, calibration_path);
    std::ostringstream report;
    report.imbue(std::locale::classic());
    report << "{\"synthetic_only\":true,\"holdout_consumed\":true,\"sessions\":" << sessions
           << ",\"trace_rows\":" << total_rows
           << ",\"primary_signal_pnl_sum_micro\":" << primary_signal
           << ",\"primary_signal_positive_seeds\":" << positive
           << ",\"primary_null_pnl_sum_micro\":" << primary_null
           << ",\"predeclared_economic_diagnostics_passed\":"
           << (primary_signal > 0 && positive >= 6 && primary_null <= 0 ? "true" : "false")
           << ",\"market_qualification\":false}\n";
    write_new(dir / "results.json", report.str());
    auto result = std::string("RPECONEVALUATED001\nfreeze ") + hash(manifest) + '\n';
    for (auto name : {"trace.csv", "summary.csv", "calibration.csv", "results.json"})
        result += file_hash(dir / name) + "  " + name + '\n';
    write_new(dir / "evaluation.manifest", result);
    write_new(dir / "evaluated.ok", hash(result));
}
} // namespace research::economic
