#include "research/reference.hpp"
#include "research/build.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
namespace research::reference {
namespace {
using Path = std::filesystem::path;
std::string hash(std::string_view s) {
    return provenance::hex(provenance::sha256(s));
}
bool hex(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
std::uint64_t number(std::string_view s) {
    std::uint64_t n{};
    auto [p, e] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (e != std::errc{} || p != s.data() + s.size() || std::to_string(n) != s)
        throw std::runtime_error("noncanonical integer");
    return n;
}
void regular(const Path& p) {
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(p)))
        throw std::runtime_error("regular file required: " + p.string());
}
std::string read(const Path& p, std::size_t limit = 1048576) {
    regular(p);
    auto n = std::filesystem::file_size(p);
    if (n > limit)
        throw std::runtime_error("read capacity");
    std::string s(static_cast<std::size_t>(n), '\0');
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    if (n)
        f.read(s.data(), static_cast<std::streamsize>(n));
    return s;
}
std::string file_hash(const Path& p) {
    regular(p);
    if (std::filesystem::file_size(p) > 536870912)
        throw std::runtime_error("payload capacity");
    provenance::Sha256 h;
    std::ifstream in(p, std::ios::binary);
    in.exceptions(std::ios::badbit);
    if (!in)
        throw std::runtime_error("open hash");
    std::array<char, 16384> bytes{};
    while (in) {
        in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (h.update({reinterpret_cast<const std::uint8_t*>(bytes.data()),
                      static_cast<std::size_t>(in.gcount())}) != Status::ok)
            throw std::runtime_error("hash capacity");
    }
    if (!in.eof())
        throw std::runtime_error("hash IO");
    return provenance::hex(h.finish());
}
void write_new(const Path& p, std::string_view s) {
    auto fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        throw std::runtime_error("exclusive output");
    std::size_t at{};
    while (at < s.size()) {
        auto n = ::write(fd, s.data() + at, s.size() - at);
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
        throw std::runtime_error("fsync");
}
void copy_new(const Path& src, const Path& dst) {
    regular(src);
    if (!std::filesystem::copy_file(src, dst))
        throw std::runtime_error("copy");
    std::filesystem::permissions(dst, std::filesystem::perms::owner_read |
                                          std::filesystem::perms::owner_write);
    auto fd = ::open(dst.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("copy sync");
    auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("copy fsync");
}
std::vector<std::string> model_names() {
    std::vector<std::string> names;
    for (const auto* f : {"null", "signal"})
        for (auto h : {500000, 1000000})
            for (auto l : {100000, 200000, 500000})
                names.push_back(std::string(f) + "_h" + std::to_string(h) + "_l" +
                                std::to_string(l) + ".model");
    return names;
}
std::vector<std::string> study_names() {
    auto out = model_names();
    for (const auto* name :
         {"protocol.txt", "protocol.sha256", "prepared.ok", "fit_started.ok", "excluded.seeds",
          "reserved.seeds", "freeze.manifest", "frozen.ok", "test_opened.ok", "evaluation.manifest",
          "evaluated.ok", "trace.csv", "summary.csv", "calibration.csv", "validation_metrics.csv",
          "results.json"})
        out.emplace_back(name);
    return out;
}
std::string recipe() {
    return "RPREFERENCE_RECIPE001\npurpose offline_research_only\nselection "
           "predeclared_primary_not_best_test_cell\nprimary signal_h1000000_l200000_fee10\ncontrol "
           "null_h1000000_l200000_fee10\nfeatures_v1 imbalance spread_ticks event_ofi_over_depth "
           "log_depth\nlabel_v1 mid_change_after_declared_latency\nunits mean_currency_per_asset "
           "residual_second_moment_currency2_per_asset2\nprice_scale 1000000\ntick_micro "
           "100\nlatency_ns 200000\nhorizon_ns 1000000\nfee_per_side_micro 10\nquantiles "
           "diagnostics_only_not_conditionally_calibrated\nvariance "
           "residual_second_moment_proxy\nparameter_uncertainty unknown\nholdout "
           "consumed_not_new_confirmation\nmarket_qualified false\nnative_outbox_supported "
           "false\nvenue current_touch_full_ioc_equal_latency_order_first\nterminal "
           "touch_mark_with_closing_fee_no_forced_fill\n";
}
std::string model_name(Role role) {
    return role == Role::signal ? "signal_h1000000_l200000.model" : "null_h1000000_l200000.model";
}
std::string config_name(std::size_t i) {
    return std::string(i < 2 ? "signal" : "null") +
           (i % 2 == 0 ? "_learned.config" : "_zero.config");
}
std::map<std::string, std::string> protocol(const Path& root, std::string_view source) {
    auto text = read(root / "protocol.txt");
    std::istringstream in(text);
    std::string line;
    std::getline(in, line);
    if (line != "RPECON001")
        throw std::runtime_error("producer protocol schema");
    std::map<std::string, std::string> fields;
    while (std::getline(in, line)) {
        auto at = line.find(' ');
        if (at == std::string::npos ||
            !fields.emplace(line.substr(0, at), line.substr(at + 1)).second)
            throw std::runtime_error("producer protocol fields");
    }
    const std::map<std::string, std::string> constants{
        {"generator", "persistent_splitmix_v1"},
        {"step_ns", "100000"},
        {"horizons_ns", "500000 1000000"},
        {"latencies_ns", "100000 200000 500000"},
        {"fees_micro", "10 100 300"},
        {"policies", "learned zero_reference"},
        {"train_seeds", "41217 41218 41219 41220"},
        {"validation_seeds", "45569 45570"},
        {"heldout_count", "8"},
        {"ridge", "0.001"},
        {"minimum_bucket", "1000000"},
        {"feature_ttl_ns", "1000000"},
        {"risk_aversion", "200"},
        {"initial_cash_micro", "1000000000"},
        {"position_limit", "8"},
        {"notional_limit_micro", "800000000"},
        {"participation", "0.1"},
        {"child_limit", "4"},
        {"short_limit", "8"},
        {"stress_ppm", "10000"},
        {"drawdown_limit_micro", "5000000"},
        {"venue", "current_touch_full_ioc_equal_latency_order_first"},
        {"terminal", "no_forced_fill_touch_mark_with_closing_fee"},
        {"primary", "signal_h1000000_l200000_fee10"},
        {"primary_diagnostics", "positive_mean_at_least_6_of_8_wins_null_nonpositive_mean"},
        {"calibration", "empirical_bias_mse_pinball10_50_90_coverage80"},
        {"annualization", "none"}};
    if (fields.size() != constants.size() + 4 || fields.at("source") != source ||
        number(fields.at("points")) < 1024 || number(fields.at("points")) > 4096)
        throw std::runtime_error("producer protocol contract");
    for (const auto& [k, v] : constants)
        if (fields.at(k) != v)
            throw std::runtime_error("producer protocol mismatch: " + k);
    if (!hex(fields.at("heldout_seed_sha256")) || !hex(fields.at("excluded_seeds_sha256")) ||
        file_hash(root / "reserved.seeds") != fields.at("heldout_seed_sha256") ||
        file_hash(root / "excluded.seeds") != fields.at("excluded_seeds_sha256"))
        throw std::runtime_error("seed commitment");
    if (hash(text) != read(root / "protocol.sha256") || read(root / "prepared.ok") != hash(text) ||
        read(root / "fit_started.ok") != hash(text))
        throw std::runtime_error("protocol markers");
    return fields;
}
std::array<std::uint64_t, 8> decode_seeds(std::string_view bytes) {
    std::istringstream in{std::string(bytes)};
    std::string line;
    std::getline(in, line);
    if (line != "RPECONSEEDS001")
        throw std::runtime_error("seeds schema");
    std::array<std::uint64_t, 8> out{};
    for (auto& seed : out) {
        std::getline(in, line);
        seed = number(line);
        if (seed == 0)
            throw std::runtime_error("zero seed");
    }
    if (std::getline(in, line))
        throw std::runtime_error("seed suffix");
    auto sorted = out;
    std::sort(sorted.begin(), sorted.end());
    if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        throw std::runtime_error("duplicate seeds");
    for (auto seed : out)
        if (std::find(study::train_seeds.begin(), study::train_seeds.end(), seed) !=
                study::train_seeds.end() ||
            std::find(study::validation_seeds.begin(), study::validation_seeds.end(), seed) !=
                study::validation_seeds.end())
            throw std::runtime_error("seed overlap");
    return out;
}
std::string upstream_trace_hash(const Path& root) {
    if (std::filesystem::exists(root / "trace.csv"))
        return file_hash(root / "trace.csv");
    auto text = read(root / "upstream_trace.commitment");
    std::istringstream in(text);
    std::string magic, key, h, n;
    std::getline(in, magic);
    in >> key >> h;
    if (magic != "RPUPSTREAMTRACE001" || key != "sha256" || !hex(h))
        throw std::runtime_error("upstream trace commitment");
    in >> key >> n;
    auto bytes = number(n);
    if (key != "bytes" || !bytes || bytes > 536870912 ||
        text != "RPUPSTREAMTRACE001\nsha256 " + h + "\nbytes " + n + '\n')
        throw std::runtime_error("upstream trace size");
    return h;
}
std::string receipt_field(const Path& root, std::string_view name) {
    auto text = read(root / "delivery_integrity.json");
    auto prefix = "\n  \"" + std::string(name) + "\": \"";
    auto at = text.find(prefix);
    if (at == std::string::npos || text.find(prefix, at + 1) != std::string::npos)
        throw std::runtime_error("upstream receipt field");
    auto value = text.substr(at + prefix.size(), 64);
    if (!hex(value) || text.substr(at + prefix.size() + 64, 2) != "\",")
        throw std::runtime_error("upstream receipt digest");
    return value;
}
void primary_trace(const Path& input, const Path& output, std::size_t points) {
    write_new(output, "");
    std::ifstream in(input);
    std::ofstream out(output);
    in.exceptions(std::ios::badbit);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    std::string line;
    std::getline(in, line);
    if (!line.starts_with("case,seed,policy,index,available,"))
        throw std::runtime_error("upstream trace schema");
    out << line << '\n';
    std::size_t rows{};
    while (std::getline(in, line))
        if (line.starts_with("signal_h1000000_l200000_fee10,") ||
            line.starts_with("null_h1000000_l200000_fee10,")) {
            out << line << '\n';
            ++rows;
        }
    if (!in.eof() || rows != 32 * points)
        throw std::runtime_error("primary trace rows");
    out.close();
    auto fd = ::open(output.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("primary trace sync");
    auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("primary trace fsync");
}
std::array<std::uint64_t, 8> seeds(const Path& root) {
    return decode_seeds(read(root / "reserved.seeds"));
}
std::string committed_read(const Path& root, std::string_view name, const Manifest& m) {
    const auto it =
        std::find_if(m.files.begin(), m.files.end(), [&](const File& f) { return f.name == name; });
    if (it == m.files.end())
        throw std::runtime_error("missing cached commitment");
    auto bytes = read(root / std::string(name));
    if (bytes.size() != it->size || hash(bytes) != it->sha256)
        throw std::runtime_error("changed cached payload");
    return bytes;
}
void evidence(const Path& root, std::string_view source, std::string_view build) {
    auto model_files = model_names();
    std::string expected = "RPECONFROZEN001\nsource " + std::string(source) + "\nbuild " +
                           std::string(build) + "\nprotocol " + file_hash(root / "protocol.txt") +
                           '\n';
    for (const auto& name : model_files)
        expected += file_hash(root / name) + "  " + name + '\n';
    expected += file_hash(root / "validation_metrics.csv") + "  validation_metrics.csv\n";
    if (read(root / "freeze.manifest") != expected || read(root / "frozen.ok") != hash(expected) ||
        read(root / "test_opened.ok") != hash(expected))
        throw std::runtime_error("producer freeze");
    std::string evaluated = "RPECONEVALUATED001\nfreeze " + hash(expected) + '\n';
    for (const auto* name : {"trace.csv", "summary.csv", "calibration.csv", "results.json"})
        evaluated += (std::string_view(name) == "trace.csv" ? upstream_trace_hash(root)
                                                            : file_hash(root / name)) +
                     "  " + name + '\n';
    if (read(root / "evaluation.manifest") != evaluated ||
        read(root / "evaluated.ok") != hash(evaluated))
        throw std::runtime_error("producer evaluation");
}
std::string build_hash(const Path& root, std::string_view source) {
    auto contract = read(root / "build-contract-release.txt");
    auto at = contract.rfind("sha256=");
    if (at == std::string::npos ||
        contract.substr(0, 7 + source.size()) != "source=" + std::string(source) ||
        contract.back() != '\n')
        throw std::runtime_error("build source");
    auto h = contract.substr(at + 7, 64);
    if (!hex(h) || hash(contract.substr(0, at)) != h || contract.substr(at) != "sha256=" + h + '\n')
        throw std::runtime_error("build contract hash");
    return h;
}
learning::Model checked_model(std::string_view bytes, std::string_view name) {
    auto decoded = learning::decode_model(bytes);
    if (!decoded)
        throw std::runtime_error("model codec");
    const auto& m = decoded.value;
    auto cfg = economic::training_config(m.config.labels.horizon, m.config.labels.latency);
    if (learning::encode_model(m) != bytes || m.config.minimum_bucket != 1000000 ||
        m.config.version != cfg.version || m.config.ridge != .001 || m.config.tick.value != 100 ||
        m.config.instrument != 1 || m.config.available.value != 19000000000 ||
        m.config.labels.fee_per_side.value != 10 || m.config.minimum_rows != 512 ||
        m.config.maximum_z != 8 || m.config.variance_floor != 1e-12 ||
        m.config.labels.max_wait.value != 200000 || m.config.labels.max_quote_gap.value != 500000 ||
        m.config.split.validation_begin.value != 20000000000 ||
        m.config.split.test_begin.value != 40000000000 ||
        m.config.split.test_end.value != 60000000000 || m.config.split.embargo.value != 2000000)
        throw std::runtime_error("model metadata");
    auto suffix = "_h" + std::to_string(m.config.labels.horizon.value) + "_l" +
                  std::to_string(m.config.labels.latency.value) + ".model";
    if (!std::string(name).ends_with(suffix))
        throw std::runtime_error("model horizon/latency name");
    return m;
}
void model_points(const learning::Model& m, std::size_t n) {
    const auto count = 4 * (n - m.config.labels.latency.value / 100000 - 1 -
                            m.config.labels.horizon.value / 100000);
    if (m.normalizer.count != count ||
        m.normalizer.training_until.value != 4000000000 + (n - 1) * 100000 ||
        m.normalizer.fitted_before.value != 20000000000)
        throw std::runtime_error("model/dataset membership");
}
std::string encoded_config(const learning::Model& m, std::size_t n, economic::Policy policy) {
    auto c = economic::configuration(m, {{200000}, {1000000}, {10}, policy, n});
    auto e = encode_config(c);
    if (!e)
        throw std::runtime_error("configuration codec");
    return {reinterpret_cast<const char*>(e.value.bytes.data()), e.value.size};
}
void dataset(const Path& root, std::size_t n) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "family,cohort,seed,slot,index,session,sequence,exchange,available,snapshot,bid,ask,bid_"
           "size,ask_size,computed,valid_until,imbalance,spread_ticks,ofi,log_depth,label_status,"
           "entry_due,entry,exit,mature_at,mid_change_twice,long_net,short_net,fold,exclusion\n";
    auto reserved = seeds(root);
    for (auto family : {study::Family::null_price, study::Family::persistent_signal})
        for (auto cohort :
             {study::Cohort::train, study::Cohort::validation, study::Cohort::heldout}) {
            const auto count = cohort == study::Cohort::train        ? 4U
                               : cohort == study::Cohort::validation ? 2U
                                                                     : 8U;
            for (std::size_t i = 0; i < count; ++i) {
                auto seed = cohort == study::Cohort::train        ? study::train_seeds[i]
                            : cohort == study::Cohort::validation ? study::validation_seeds[i]
                                                                  : reserved[i];
                auto slot = cohort == study::Cohort::heldout ? 0 : i;
                auto t = economic::trajectory(family, seed, cohort, slot, n, {1000000}, {200000});
                for (std::size_t j = 0; j < t.rows.size(); ++j) {
                    const auto& row = t.rows[j];
                    const auto& f = row.request.features;
                    const auto& q = f.quote;
                    auto x = data::feature_vector(f);
                    if (!x)
                        throw std::runtime_error("dataset features");
                    auto member =
                        data::membership(row, economic::training_config({1000000}, {200000}).split);
                    auto index = [](std::size_t v) {
                        return v == data::no_quote ? -1 : static_cast<std::int64_t>(v);
                    };
                    out << (family == study::Family::null_price ? "null" : "signal") << ','
                        << (cohort == study::Cohort::train        ? "train"
                            : cohort == study::Cohort::validation ? "validation"
                                                                  : "consumed_test")
                        << ',' << seed << ',' << slot << ',' << j << ',' << q.stamp.identity.session
                        << ',' << q.stamp.sequence << ',' << q.stamp.exchange.value << ','
                        << q.stamp.available.value << ',' << q.stamp.full_snapshot << ','
                        << q.bid.value << ',' << q.ask.value << ',' << q.bid_size.value << ','
                        << q.ask_size.value << ',' << f.computed.value << ',' << f.valid_until.value
                        << ',' << x.value[0] << ',' << x.value[1] << ',' << x.value[2] << ','
                        << x.value[3] << ',' << static_cast<unsigned>(row.status) << ','
                        << row.entry_due.value << ',' << index(row.entry_index) << ','
                        << index(row.exit_index) << ',' << row.mature_at.value << ','
                        << row.mid_change_twice << ',' << row.long_net.value << ','
                        << row.short_net.value << ',' << static_cast<unsigned>(member.fold) << ','
                        << static_cast<unsigned>(member.reason) << '\n';
                }
            }
        }
    write_new(root / "dataset.csv", out.str());
}
} // namespace
std::vector<std::string> payload_names() {
    auto names = study_names();
    names.erase(std::find(names.begin(), names.end(), "trace.csv"));
    for (const auto* name :
         {"source-manifest.sha256", "build-contract-release.txt", "independent_reference.json",
          "increment_018.md", "economic_protocol_v1.md", "producer_sources.tar.gz", "dataset.csv",
          "recipe.txt", "delivery_integrity.json", "primary_trace.csv",
          "upstream_trace.commitment"})
        names.emplace_back(name);
    for (std::size_t i = 0; i < 4; ++i)
        names.push_back(config_name(i));
    std::sort(names.begin(), names.end());
    return names;
}
std::string encode_manifest(const Manifest& m) {
    auto names = payload_names();
    if (!hex(m.producer_source) || !hex(m.producer_build) || !hex(m.materializer_source) ||
        m.points < 1024 || m.points > 4096 || m.files.size() != names.size())
        return {};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "RPREFERENCE001\nproducer_source " << m.producer_source << "\nproducer_build "
        << m.producer_build << "\nmaterializer_source " << m.materializer_source << "\npoints "
        << m.points
        << "\npurpose offline_research_only\nselection "
           "predeclared_primary_not_best_test_cell\nquantiles "
           "diagnostics_only\nparameter_uncertainty unknown\nmarket_qualified "
           "false\nnative_outbox_supported false\n";
    std::uint64_t total{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& f = m.files[i];
        if (f.name != names[i] || !hex(f.sha256) || f.size > 536870912)
            return {};
        total += f.size;
        out << "file " << f.sha256 << ' ' << f.size << ' ' << f.name << '\n';
    }
    if (total > 1073741824)
        return {};
    return out.str();
}
Result<Manifest> decode_manifest(std::string_view text) {
    if (text.size() > 16384)
        return {{}, Status::capacity};
    try {
        Manifest m;
        std::istringstream in{std::string(text)};
        std::string line;
        std::getline(in, line);
        if (line != "RPREFERENCE001")
            return {{}, Status::incompatible};
        for (auto* field : {&m.producer_source, &m.producer_build, &m.materializer_source}) {
            std::getline(in, line);
            auto at = line.find(' ');
            if (at == std::string::npos)
                return {};
            *field = line.substr(at + 1);
        }
        std::getline(in, line);
        auto at = line.find(' ');
        if (at == std::string::npos)
            return {};
        m.points = static_cast<std::size_t>(number(line.substr(at + 1)));
        for (unsigned i = 0; i < 6; ++i)
            if (!std::getline(in, line))
                return {};
        while (std::getline(in, line)) {
            std::istringstream fields(line);
            std::string tag, n;
            File f;
            fields >> tag >> f.sha256 >> n >> f.name;
            fields >> std::ws;
            if (!fields.eof() || tag != "file")
                return {};
            f.size = number(n);
            m.files.push_back(std::move(f));
        }
        return encode_manifest(m) == text ? Result<Manifest>{m, Status::ok} : Result<Manifest>{};
    } catch (const std::exception&) {
        return {};
    }
}
std::string create(const Path& delivery, const Path& archive, const Path& output) {
    auto source = hash(read(delivery / "source-manifest.sha256"));
    if (receipt_field(delivery, "source_hash") != source ||
        receipt_field(delivery, "source_archive_sha256") != file_hash(archive))
        throw std::runtime_error("producer archive receipt");
    auto build = build_hash(delivery, source);
    auto study = delivery / "study";
    auto fields = protocol(study, source);
    evidence(study, source, build);
    auto points = static_cast<std::size_t>(number(fields.at("points")));
    for (const auto& name : model_names())
        model_points(checked_model(read(study / name), name), points);
    if (!std::filesystem::create_directory(output))
        throw std::runtime_error("new bundle directory required");
    std::filesystem::permissions(output, std::filesystem::perms::owner_all);
    for (const auto& name : study_names())
        if (name != "trace.csv")
            copy_new(study / name, output / name);
    primary_trace(study / "trace.csv", output / "primary_trace.csv", points);
    write_new(output / "upstream_trace.commitment",
              "RPUPSTREAMTRACE001\nsha256 " + file_hash(study / "trace.csv") + "\nbytes " +
                  std::to_string(std::filesystem::file_size(study / "trace.csv")) + '\n');
    for (const auto* name :
         {"source-manifest.sha256", "build-contract-release.txt", "independent_reference.json",
          "increment_018.md", "economic_protocol_v1.md", "delivery_integrity.json"})
        copy_new(delivery / name, output / name);
    copy_new(archive, output / "producer_sources.tar.gz");
    write_new(output / "recipe.txt", recipe());
    for (std::size_t i = 0; i < 4; ++i) {
        auto role = i < 2 ? Role::signal : Role::null_control;
        auto policy = i % 2 == 0 ? economic::Policy::learned : economic::Policy::zero_reference;
        auto name = model_name(role);
        auto model = checked_model(read(output / name), name);
        write_new(output / config_name(i), encoded_config(model, points, policy));
    }
    dataset(output, points);
    Manifest m{source, build, source_hash, points, {}};
    for (const auto& name : payload_names())
        m.files.push_back(
            {name, file_hash(output / name), std::filesystem::file_size(output / name)});
    auto encoded = encode_manifest(m);
    if (encoded.empty())
        throw std::runtime_error("manifest capacity");
    write_new(output / "bundle.manifest", encoded);
    auto commitment = hash(encoded);
    write_new(output / "sealed.ok", commitment);
    return commitment;
}
Frozen load(const Path& root, std::string_view expected, Use use) {
    if (use != Use::offline_research)
        throw std::invalid_argument("live use unsupported: research reference only");
    if (!hex(expected))
        throw std::invalid_argument("external manifest commitment required");
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(root)))
        throw std::runtime_error("bundle directory");
    auto text = read(root / "bundle.manifest", 16384);
    if (hash(text) != expected || read(root / "sealed.ok") != expected)
        throw std::runtime_error("bundle commitment");
    auto m = decode_manifest(text);
    if (!m)
        throw std::runtime_error("bundle manifest contract");
    auto names = payload_names();
    names.push_back("bundle.manifest");
    names.push_back("sealed.ok");
    std::sort(names.begin(), names.end());
    std::vector<std::string> actual;
    for (const auto& e : std::filesystem::directory_iterator(root))
        actual.push_back(e.path().filename().string());
    std::sort(actual.begin(), actual.end());
    if (actual != names)
        throw std::runtime_error("unexpected or missing payload");
    for (const auto& f : m.value.files)
        if (std::filesystem::file_size(root / f.name) != f.size ||
            file_hash(root / f.name) != f.sha256)
            throw std::runtime_error("payload commitment: " + f.name);
    if (hash(read(root / "source-manifest.sha256")) != m.value.producer_source ||
        receipt_field(root, "source_hash") != m.value.producer_source ||
        receipt_field(root, "source_archive_sha256") !=
            file_hash(root / "producer_sources.tar.gz") ||
        build_hash(root, m.value.producer_source) != m.value.producer_build ||
        read(root / "recipe.txt") != recipe())
        throw std::runtime_error("reference provenance/recipe");
    auto fields = protocol(root, m.value.producer_source);
    if (number(fields.at("points")) != m.value.points)
        throw std::runtime_error("reference dataset points");
    evidence(root, m.value.producer_source, m.value.producer_build);
    Frozen out;
    out.manifest_ = m.value;
    out.commitment_ = expected;
    out.consumed_seeds_ = decode_seeds(committed_read(root, "reserved.seeds", out.manifest_));
    for (const auto& name : model_names())
        model_points(checked_model(read(root / name), name), out.manifest_.points);
    for (std::size_t role = 0; role < 2; ++role) {
        auto name = model_name(role == 0 ? Role::signal : Role::null_control);
        out.models_[role] = committed_read(root, name, out.manifest_);
        auto model = checked_model(out.models_[role], name);
        for (std::size_t p = 0; p < 2; ++p) {
            auto i = role * 2 + p;
            auto cfg = committed_read(root, config_name(i), out.manifest_);
            if (cfg != encoded_config(model, out.manifest_.points,
                                      p == 0 ? economic::Policy::learned
                                             : economic::Policy::zero_reference))
                throw std::runtime_error("configuration mismatch");
            auto decoded =
                decode_config({reinterpret_cast<const std::byte*>(cfg.data()), cfg.size()});
            if (!decoded)
                throw std::runtime_error("configuration decode");
            out.configs_[i] = decoded.value;
        }
    }
    return out;
}
std::string_view Frozen::model(Role role) const {
    if (role > Role::null_control)
        throw std::invalid_argument("reference role");
    return models_[static_cast<std::size_t>(role)];
}
const PipelineConfig& Frozen::config(Role role, economic::Policy policy) const {
    if (role > Role::null_control || policy > economic::Policy::zero_reference)
        throw std::invalid_argument("reference role/policy");
    return configs_[static_cast<std::size_t>(role) * 2 + static_cast<std::size_t>(policy)];
}
std::unique_ptr<economic::Runner> Frozen::make_runner(Role role, economic::Policy policy) const {
    if (role > Role::null_control || policy > economic::Policy::zero_reference)
        throw std::invalid_argument("reference role/policy");
    return std::make_unique<economic::Runner>(
        models_[static_cast<std::size_t>(role)],
        economic::Config{{200000}, {1000000}, {10}, policy, manifest_.points});
}
} // namespace research::reference
