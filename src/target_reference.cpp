#include "research/target_reference.hpp"
#include "research/build.hpp"
#include "research/sha256.hpp"
#include "research/target_math_contract.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unistd.h>
namespace research::target_reference {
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
constexpr std::string_view producer =
    "4e0ee0715fd63737799a3f2995a382645224fd5c29a1da55278c5f26defd0785";
constexpr std::string_view archive_hash =
    "51ec24691a8d08a142dbfc7f7d71ecbb1df1caee4510e7f4ae108304259b6c7e";
constexpr std::string_view receipt_hash =
    "ff9bb1e51468a9af41e8a091119ae7206cb6ce3b8be8def122680d2f06c682b1";
constexpr std::string_view core_header =
    "run,index,events,digest,cash,position,fees,pending_buy,pending_sell,target,suggested,equity,"
    "drawdown,exposure,submits,fills,cancels";
constexpr std::string_view summary_header =
    "run,seed,family,mean,fee,policy,variant,gain,cash,position,fees,pnl,drawdown,exposure,"
    "turnover,closing,gross,spread,digest";
std::string config_name(unsigned m, unsigned fee, unsigned p) {
    return "configs/m" + std::to_string(m) + "f" + std::to_string(fee) + "p" + std::to_string(p) +
           ".bin";
}
std::string image(const PipelineConfig& c) {
    auto x = encode_config(c);
    if (!x)
        throw std::runtime_error("config codec");
    return {reinterpret_cast<const char*>(x.value.bytes.data()), x.value.size};
}
std::vector<std::string> fields(std::string_view line) {
    std::istringstream in{std::string(line)};
    std::vector<std::string> out;
    std::string item;
    while (std::getline(in, item, ','))
        out.push_back(item);
    return out;
}
std::vector<std::vector<std::string>> table(std::string_view text, std::string_view header,
                                            std::size_t width, std::size_t count) {
    std::istringstream in{std::string(text)};
    std::string line;
    std::getline(in, line);
    if (line != header)
        throw std::runtime_error("CSV schema");
    std::vector<std::vector<std::string>> rows;
    while (std::getline(in, line)) {
        auto f = fields(line);
        if (f.size() != width)
            throw std::runtime_error("CSV width");
        rows.push_back(std::move(f));
    }
    if (rows.size() != count)
        throw std::runtime_error("CSV count");
    return rows;
}
std::string json_string(std::string_view text, std::string_view key) {
    const auto token = '"' + std::string(key) + '"';
    const auto at = text.find(token);
    if (at == text.npos || text.find(token, at + token.size()) != text.npos)
        throw std::runtime_error("receipt key");
    const auto colon = text.find(':', at + token.size()), start = text.find('"', colon + 1),
               end = text.find('"', start + 1);
    if (colon == text.npos || start == text.npos || end == text.npos)
        throw std::runtime_error("receipt field");
    return std::string(text.substr(start + 1, end - start - 1));
}
std::string math_inventory(std::string_view source) {
    std::map<std::string, std::string> entries;
    std::istringstream in{std::string(source)};
    std::string h, n;
    while (in >> h >> n)
        if (!hex(h) || !entries.emplace(n, h).second)
            throw std::runtime_error("source manifest");
    std::string out;
    for (auto name : math_files) {
        auto it = entries.find(std::string(name));
        if (it == entries.end())
            throw std::runtime_error("math file absent");
        out += it->second + "  " + std::string(name) + '\n';
    }
    return out;
}
std::array<std::uint64_t, 8> seeds(std::string_view text) {
    std::array<std::uint64_t, 8> out{};
    std::istringstream in{std::string(text)};
    std::string s, canonical;
    for (auto& n : out) {
        if (!(in >> s) || (n = number(s)) == 0)
            throw std::runtime_error("seeds");
        canonical += s + '\n';
    }
    if (in >> s || canonical != text)
        throw std::runtime_error("seed suffix");
    auto sorted = out;
    std::sort(sorted.begin(), sorted.end());
    if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        throw std::runtime_error("duplicate seeds");
    return out;
}
ablation::Config setting(unsigned mean, unsigned policy) {
    ablation::Config c{};
    c.mean = static_cast<ablation::MeanCase>(mean);
    if (policy) {
        const auto v = (policy - 1) / 8 + 1;
        c.selection = {static_cast<DecisionVariant>(v),
                       {v == 1 ? 8 : 0},
                       static_cast<std::uint8_t>((policy - 1) % 8 + 1)};
    }
    return c;
}
struct Selection {
    std::array<std::array<unsigned, 5>, 2> policies{};
    std::array<std::array<std::uint64_t, 5>, 2> exposure{};
};
Selection selections(std::string_view val, std::string_view sel) {
    std::map<std::tuple<unsigned, unsigned, unsigned, unsigned>, std::uint64_t> exposure;
    for (const auto& r : table(val, "family,mean,fee,policy,exposure", 5, 750)) {
        auto f = static_cast<unsigned>(number(r[0])), m = static_cast<unsigned>(number(r[1])),
             fee = static_cast<unsigned>(number(r[2])), p = static_cast<unsigned>(number(r[3]));
        if (f > 1 || m > 4 || (fee != 10 && fee != 100 && fee != 300) || p > 24 ||
            !exposure.emplace(std::tuple{f, m, fee, p}, number(r[4])).second)
            throw std::runtime_error("validation key");
    }
    Selection out;
    std::set<std::tuple<unsigned, unsigned, unsigned, unsigned>> seen;
    for (const auto& r :
         table(sel, "family,mean,fee,variant,policy,baseline_exposure,control_exposure", 7, 90)) {
        const auto f = static_cast<unsigned>(number(r[0])), m = static_cast<unsigned>(number(r[1])),
                   fee = static_cast<unsigned>(number(r[2])),
                   v = static_cast<unsigned>(number(r[3])), p = static_cast<unsigned>(number(r[4]));
        if (f > 1 || m > 4 || v < 1 || v > 3 || (fee != 10 && fee != 100 && fee != 300) ||
            !seen.emplace(f, m, fee, v).second)
            throw std::runtime_error("selection key");
        const auto baseline = exposure.at({f, m, fee, 0});
        auto distance = [&](unsigned x) {
            const auto value = exposure.at({f, m, fee, x});
            return value > baseline ? value - baseline : baseline - value;
        };
        unsigned best = 1 + (v - 1) * 8;
        for (unsigned x = best + 1; x <= v * 8; ++x)
            if (distance(x) < distance(best))
                best = x;
        if (p != best || number(r[5]) != baseline || number(r[6]) != exposure.at({f, m, fee, p}))
            throw std::runtime_error("exposure selection changed");
        if (m == 2 && fee == 100) {
            out.policies[f][v] = p;
            out.exposure[f][v] = number(r[6]);
            out.exposure[f][0] = baseline;
        }
    }
    return out;
}
std::string recipe() {
    return "RPTARGET_RECIPE001\npurpose offline_research_only\nselection "
           "predeclared_complete_not_best_pnl\nprimary informative_mean2_fee100_policy0\ncontrols "
           "exposure_validation_not_pnl\nzero mean0_fee100_policy0\nforecast "
           "declared_scenario_not_learned\npoints 256\nnew_statistical_confirmation "
           "false\nadvantage_beyond_exposure not_demonstrated_in_primary\nmarket_qualified "
           "false\nnative_outbox_supported false\n";
}
std::string registry(const Selection& s) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "family,role,mean,fee,policy,variant,gain,fixed_size,coefficient,variance,ambiguity,"
           "gamma,position_limit,notional_limit,child_limit,latency,horizon,config_sha256\n";
    for (unsigned f = 0; f < 2; ++f)
        for (unsigned role = 0; role < 5; ++role) {
            auto m = role == 4 ? 0U : 2U, p = s.policies[f][role];
            auto c = ablation::configuration(setting(m, p));
            out << f << ',' << role << ',' << m << ",100," << p << ','
                << static_cast<unsigned>(c.decision_policy.variant) << ','
                << static_cast<unsigned>(c.decision_policy.exposure_eighths) << ','
                << c.decision_policy.fixed_sign_size.value << ','
                << c.forecast.imbalance_coefficient << ',' << c.forecast.variance << ','
                << c.forecast.ambiguity << ',' << c.target.risk_aversion << ','
                << c.risk.max_position.value << ',' << c.risk.max_notional.value << ','
                << c.tracking.max_child.value << ',' << c.order_latency.value << ','
                << c.forecast.horizon.value << ',' << hash(image(c)) << '\n';
        }
    return out.str();
}
std::string committed(const Path& root, std::string_view name, const Manifest& m,
                      std::size_t limit = 4194304) {
    const auto it =
        std::find_if(m.files.begin(), m.files.end(), [&](const File& f) { return f.name == name; });
    if (it == m.files.end())
        throw std::runtime_error("unlisted payload");
    auto s = read(root / std::string(name), limit);
    if (s.size() != it->size || hash(s) != it->sha256)
        throw std::runtime_error("payload changed during load");
    return s;
}
void sync_dir(const Path& p) {
    int fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        throw std::runtime_error("directory sync open");
    const auto r = ::fsync(fd);
    ::close(fd);
    if (r)
        throw std::runtime_error("directory sync");
}
std::set<std::uint64_t> selected_ids(const std::array<std::uint64_t, 8>& values,
                                     const Selection& s) {
    std::set<std::uint64_t> out;
    for (std::size_t k = 0; k < values.size(); ++k)
        for (unsigned f = 0; f < 2; ++f)
            for (unsigned role = 0; role < 5; ++role)
                out.insert(k * 750 + f * 375 + (role == 4 ? 0U : 150U) + 25 + s.policies[f][role] +
                           1);
    return out;
}
void subset(const Path& source, const Path& target, std::string_view header,
            const std::set<std::uint64_t>& ids, std::size_t expected) {
    regular(source);
    std::ifstream in(source);
    std::string line;
    std::getline(in, line);
    if (line != header)
        throw std::runtime_error("subset header");
    std::ostringstream out;
    out << line << '\n';
    std::size_t count{};
    while (std::getline(in, line)) {
        const auto at = line.find(',');
        if (at == line.npos)
            throw std::runtime_error("subset row");
        if (ids.contains(number(std::string_view(line).substr(0, at)))) {
            out << line << '\n';
            ++count;
        }
    }
    if (!in.eof() || count != expected)
        throw std::runtime_error("subset count");
    write_new(target, out.str());
}
} // namespace
std::string_view arithmetic_contract() noexcept {
    return math_contract_hash;
}
std::vector<std::string> payload_names() {
    std::vector<std::string> names;
    for (unsigned m = 0; m < 5; ++m)
        for (unsigned fee : {10U, 100U, 300U})
            for (unsigned p = 0; p < 25; ++p)
                names.push_back(config_name(m, fee, p));
    for (const char* n : {"points.txt",
                          "protocol.txt",
                          "validation_exposure.csv",
                          "selection.csv",
                          "source.txt",
                          "build.txt",
                          "reserved.commitment",
                          "excluded.seeds",
                          "reserved.seeds",
                          "freeze.sha256",
                          ".opened",
                          "summary.csv",
                          "paired.csv",
                          "market.csv",
                          "producer-source.sha256",
                          "producer-build.txt",
                          "producer-receipt.json",
                          "producer-sources.tar.gz",
                          "producer-independent.json",
                          "producer-report.md",
                          "math-contract.sha256",
                          "registry.csv",
                          "recipe.txt",
                          "expected-core.csv",
                          "expected-summary.csv",
                          "upstream-trace.commitment"})
        names.emplace_back(n);
    std::sort(names.begin(), names.end());
    return names;
}
std::string encode_manifest(const Manifest& m) {
    auto names = payload_names();
    if (m.producer_source != producer || !hex(m.producer_build) || !hex(m.materializer_source) ||
        !hex(m.math_contract) || m.files.size() != names.size())
        return {};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "RPTARGET001\nproducer_source " << m.producer_source << "\nproducer_build "
        << m.producer_build << "\nmaterializer_source " << m.materializer_source
        << "\nmath_contract " << m.math_contract << "\n"
        << recipe();
    std::uint64_t total{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& f = m.files[i];
        if (f.name != names[i] || !hex(f.sha256) || f.size > 16777216)
            return {};
        total += f.size;
        out << "file " << f.sha256 << ' ' << f.size << ' ' << f.name << '\n';
    }
    if (total > 67108864)
        return {};
    return out.str();
}
Result<Manifest> decode_manifest(std::string_view text) {
    if (text.size() > 131072)
        return {{}, Status::capacity};
    try {
        Manifest m;
        std::istringstream in{std::string(text)};
        std::string line;
        std::getline(in, line);
        if (line != "RPTARGET001")
            return {{}, Status::incompatible};
        for (auto* field :
             {&m.producer_source, &m.producer_build, &m.materializer_source, &m.math_contract}) {
            std::getline(in, line);
            const auto at = line.find(' ');
            if (at == line.npos)
                return {};
            *field = line.substr(at + 1);
        }
        const auto r = recipe();
        for (char c : r) {
            if (in.get() != static_cast<unsigned char>(c))
                return {};
        }
        while (std::getline(in, line)) {
            std::istringstream row(line);
            std::string tag, h, n, name, extra;
            if (!(row >> tag >> h >> n >> name) || row >> extra || tag != "file")
                return {};
            m.files.push_back({name, h, number(n)});
        }
        if (encode_manifest(m) != text)
            return {};
        return {m, Status::ok};
    } catch (const std::exception&) {
        return {};
    }
}
std::string create(const Path& delivery, const Path& archive, const Path& output) {
    const auto receipt = read(delivery / "delivery_integrity.json");
    if (hash(receipt) != receipt_hash || json_string(receipt, "source_hash") != producer ||
        file_hash(archive) != archive_hash)
        throw std::runtime_error("025 producer pin");
    if (!std::filesystem::create_directory(output))
        throw std::runtime_error("new bundle required");
    std::filesystem::create_directory(output / "configs");
    const auto proof = [&](const Path& src, std::string_view key) {
        if (file_hash(src) != json_string(receipt, key))
            throw std::runtime_error("025 proof changed: " + std::string(key));
    };
    for (const auto& name : payload_names()) {
        if (name.starts_with("producer-") || name == "math-contract.sha256" ||
            name == "registry.csv" || name == "recipe.txt" || name == "expected-core.csv" ||
            name == "expected-summary.csv" || name == "upstream-trace.commitment")
            continue;
        proof(delivery / "study-release" / name, "study-release/" + name);
        copy_new(delivery / "study-release" / name, output / name);
    }
    for (const auto& pair : std::array<std::pair<const char*, const char*>, 5>{
             {{"source-manifest.sha256", "producer-source.sha256"},
              {"build-contract-release.txt", "producer-build.txt"},
              {"delivery_integrity.json", "producer-receipt.json"},
              {"independent_reference.json", "producer-independent.json"},
              {"increment_025.md", "producer-report.md"}}}) {
        if (std::string_view(pair.first) != "delivery_integrity.json")
            proof(delivery / pair.first, pair.first);
        copy_new(delivery / pair.first, output / pair.second);
    }
    copy_new(archive, output / "producer-sources.tar.gz");
    const auto inventory = math_inventory(read(output / "producer-source.sha256"));
    if (hash(inventory) != math_contract_hash)
        throw std::runtime_error("C01 arithmetic differs from 025");
    write_new(output / "math-contract.sha256", inventory);
    const auto selected =
        selections(read(output / "validation_exposure.csv"), read(output / "selection.csv"));
    const auto values = seeds(read(output / "reserved.seeds"));
    proof(delivery / "study-release/trace.csv", "study-release/trace.csv");
    const auto ids = selected_ids(values, selected);
    subset(delivery / "study-release/trace.csv", output / "expected-core.csv", core_header, ids,
           20480);
    subset(delivery / "study-release/summary.csv", output / "expected-summary.csv", summary_header,
           ids, 80);
    write_new(output / "upstream-trace.commitment",
              file_hash(delivery / "study-release/trace.csv") + "  " +
                  std::to_string(std::filesystem::file_size(delivery / "study-release/trace.csv")) +
                  "\n");
    write_new(output / "recipe.txt", recipe());
    write_new(output / "registry.csv", registry(selected));
    Manifest m{
        std::string(producer), read(output / "build.txt"), source_hash, math_contract_hash, {}};
    if (m.producer_build.ends_with('\n'))
        m.producer_build.pop_back();
    for (const auto& name : payload_names())
        m.files.push_back(
            {name, file_hash(output / name), std::filesystem::file_size(output / name)});
    const auto encoded = encode_manifest(m);
    if (encoded.empty())
        throw std::runtime_error("manifest contract");
    write_new(output / "bundle.manifest", encoded);
    const auto commitment = hash(encoded);
    write_new(output / "sealed.ok", commitment);
    for (const auto& name : payload_names())
        std::filesystem::permissions(output / name, std::filesystem::perms::owner_read);
    sync_dir(output / "configs");
    sync_dir(output);
    sync_dir(output.parent_path().empty() ? Path(".") : output.parent_path());
    return commitment;
}
Frozen load(const Path& root, std::string_view expected, Use use) {
    if (use != Use::offline_research)
        throw std::invalid_argument("target reference is offline research only");
    if (!hex(expected))
        throw std::invalid_argument("external target commitment required");
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(root)))
        throw std::runtime_error("bundle directory");
    const auto text = read(root / "bundle.manifest", 131072);
    if (hash(text) != expected || read(root / "sealed.ok") != expected)
        throw std::runtime_error("target commitment");
    auto decoded = decode_manifest(text);
    if (!decoded)
        throw std::runtime_error("target schema");
    const auto& m = decoded.value;
    auto names = payload_names();
    names.push_back("bundle.manifest");
    names.push_back("sealed.ok");
    std::sort(names.begin(), names.end());
    std::vector<std::string> actual;
    for (const auto& e : std::filesystem::recursive_directory_iterator(root)) {
        const auto rel = std::filesystem::relative(e.path(), root).generic_string();
        const auto status = e.symlink_status();
        if (std::filesystem::is_directory(status)) {
            if (rel != "configs")
                throw std::runtime_error("unexpected directory");
        } else {
            regular(e.path());
            actual.push_back(rel);
        }
    }
    std::sort(actual.begin(), actual.end());
    if (actual != names)
        throw std::runtime_error("payload inventory");
    for (const auto& f : m.files)
        if (std::filesystem::file_size(root / f.name) != f.size ||
            file_hash(root / f.name) != f.sha256)
            throw std::runtime_error("payload integrity: " + f.name);
    const auto receipt = committed(root, "producer-receipt.json", m),
               source = committed(root, "producer-source.sha256", m);
    if (hash(receipt) != receipt_hash || hash(source) != producer ||
        file_hash(root / "producer-sources.tar.gz") != archive_hash ||
        m.math_contract != math_contract_hash ||
        committed(root, "math-contract.sha256", m) != math_inventory(source) ||
        hash(math_inventory(source)) != m.math_contract ||
        committed(root, "recipe.txt", m) != recipe())
        throw std::runtime_error("target provenance/math contract");
    if (committed(root, "source.txt", m) != std::string(producer) + '\n' ||
        committed(root, "build.txt", m) != m.producer_build + '\n' ||
        committed(root, "protocol.txt", m) != ablation::protocol() ||
        committed(root, "points.txt", m) != "256\n" ||
        committed(root, ".opened", m) != "consumed\n")
        throw std::runtime_error("025 protocol");
    // Bind upstream data to the pinned 025 receipt, not only this bundle's manifest.
    for (const auto& file : m.files) {
        const auto& n = file.name;
        const bool derived = n.starts_with("producer-") || n == "math-contract.sha256" ||
                             n == "registry.csv" || n == "recipe.txt" || n == "expected-core.csv" ||
                             n == "expected-summary.csv" || n == "upstream-trace.commitment";
        if (!derived && file.sha256 != json_string(receipt, "study-release/" + n))
            throw std::runtime_error("upstream receipt binding");
    }
    for (const auto& entry : std::array<std::pair<const char*, const char*>, 4>{
             {{"producer-source.sha256", "source-manifest.sha256"},
              {"producer-build.txt", "build-contract-release.txt"},
              {"producer-independent.json", "independent_reference.json"},
              {"producer-report.md", "increment_025.md"}}})
        if (hash(committed(root, entry.first, m)) != json_string(receipt, entry.second))
            throw std::runtime_error("producer proof binding");
    const auto build = committed(root, "producer-build.txt", m);
    if (build.find("source=" + std::string(producer) + '\n') != 0 ||
        build.find("sha256=" + m.producer_build + '\n') == build.npos)
        throw std::runtime_error("producer build contract");
    std::istringstream frozen(committed(root, "freeze.sha256", m));
    std::string h, n;
    std::set<std::string> seen;
    while (frozen >> h >> n) {
        if (!seen.insert(n).second || !hex(h) || hash(committed(root, n, m)) != h)
            throw std::runtime_error("025 freeze");
    }
    if (seen.size() != 383)
        throw std::runtime_error("025 freeze count");
    Frozen out;
    out.manifest_ = m;
    out.commitment_ = expected;
    const auto seedtext = committed(root, "reserved.seeds", m);
    out.seeds_ = seeds(seedtext);
    if (hash(seedtext) + '\n' != committed(root, "reserved.commitment", m))
        throw std::runtime_error("consumed seed commitment");
    std::istringstream excluded(committed(root, "excluded.seeds", m));
    std::uint64_t value{};
    while (excluded >> value)
        if (std::find(out.seeds_.begin(), out.seeds_.end(), value) != out.seeds_.end())
            throw std::runtime_error("seed reuse");
    const auto selected = selections(committed(root, "validation_exposure.csv", m),
                                     committed(root, "selection.csv", m));
    if (committed(root, "registry.csv", m) != registry(selected))
        throw std::runtime_error("parameter registry");
    out.policies_ = selected.policies;
    out.validation_exposure_ = selected.exposure;
    for (unsigned mean = 0; mean < 5; ++mean)
        for (unsigned fee : {10U, 100U, 300U})
            for (unsigned p = 0; p < 25; ++p) {
                auto c = setting(mean, p);
                c.fee_per_asset = {fee};
                const auto bytes = committed(root, config_name(mean, fee, p), m);
                if (bytes != image(ablation::configuration(c)))
                    throw std::runtime_error("frozen configuration differs");
            }
    for (unsigned f = 0; f < 2; ++f)
        for (unsigned r = 0; r < 5; ++r) {
            const auto bytes =
                committed(root, config_name(r == 4 ? 0U : 2U, 100, out.policies_[f][r]), m);
            auto c =
                decode_config({reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()});
            if (!c)
                throw std::runtime_error("configuration decode");
            out.configs_[f][r] = c.value;
        }
    // Reconstruct and compare the committed market before caching any paths.
    std::ostringstream market;
    market.imbue(std::locale::classic());
    market << "seed,family,index,time,bid,ask,bid_size,ask_size\n";
    for (std::size_t k = 0; k < 8; ++k)
        for (unsigned f = 0; f < 2; ++f) {
            auto& q = out.quotes_[k][f];
            q = ablation::market(static_cast<ablation::Family>(f), out.seeds_[k], 256);
            for (std::size_t i = 0; i < q.size(); ++i) {
                const auto& o = q[i];
                market << out.seeds_[k] << ',' << f << ',' << i << ',' << o.stamp.available.value
                       << ',' << o.bid.value << ',' << o.ask.value << ',' << o.bid_size.value << ','
                       << o.ask_size.value << '\n';
            }
        }
    if (market.str() != committed(root, "market.csv", m))
        throw std::runtime_error("market recipe differs");
    for (const auto& f : m.files) {
        if (f.name == "expected-core.csv")
            out.expected_core_ = f.sha256;
        if (f.name == "expected-summary.csv")
            out.expected_summary_ = f.sha256;
    }
    return out;
}
const PipelineConfig& Frozen::config(Role role, ablation::Family family) const {
    if (role > Role::zero_mean || family > ablation::Family::null_price)
        throw std::invalid_argument("target reference role/family");
    return configs_[static_cast<std::size_t>(family)][static_cast<std::size_t>(role)];
}
unsigned Frozen::policy(Role role, ablation::Family family) const {
    (void)config(role, family);
    return policies_[static_cast<std::size_t>(family)][static_cast<std::size_t>(role)];
}
std::unique_ptr<ablation::Runner> Frozen::make_runner(Role role, ablation::Family family) const {
    const auto& c = config(role, family);
    auto cfg = setting(role == Role::zero_mean ? 0U : 2U, policy(role, family));
    if (image(ablation::configuration(cfg)) != image(c))
        throw std::runtime_error("cached target mismatch");
    return std::make_unique<ablation::Runner>(cfg);
}
CostDecision Frozen::decide(const Account& a, const Forecast& f, const Observation& o, Time now,
                            const Permission& permission) const noexcept {
    const auto& c = configs_[0][0];
    if (f.horizon != c.forecast.horizon || o.stamp.identity != c.identity) {
        CostDecision out{};
        out.status = Status::incompatible;
        return out;
    }
    return cost_decision(
        a, f, o, now, permission,
        {c.target, c.risk, c.tracking, c.quantity_step, c.cost_runtime.model, c.decision_policy});
}
void replay(const Frozen& ref, Cohort cohort, const Path& output) {
    if (cohort > Cohort::consumed_test)
        throw std::invalid_argument("target replay cohort");
    if (!std::filesystem::create_directory(output))
        throw std::runtime_error("new replay output required");
    std::ofstream core(output / "core.csv"), summary(output / "summary.csv"),
        decisions(output / "decisions.csv"), metadata(output / "replay.json");
    for (auto* out : {&core, &summary, &decisions, &metadata}) {
        out->exceptions(std::ios::badbit | std::ios::failbit);
        out->imbue(std::locale::classic());
        *out << std::setprecision(17);
    }
    core << core_header << '\n';
    summary << summary_header << '\n';
    decisions
        << "run,index,role,family,decision_id,current,candidate,target,status,reason,constraints,"
           "created,evaluated,valid_until,horizon,mean,variance,ambiguity,curvature,objective,"
           "change_cost,entry,adjustment,exit,borrow,total,cost_source,cost_version\n";
    const auto count = cohort == Cohort::consumed_test ? 8U : 2U;
    std::array<std::array<std::uint64_t, 5>, 2> exposure{};
    std::uint64_t rows{}, sessions{};
    for (std::size_t k = 0; k < count; ++k)
        for (unsigned f = 0; f < 2; ++f) {
            const auto family = static_cast<ablation::Family>(f);
            const auto seed =
                cohort == Cohort::consumed_test ? ref.seeds_[k] : (k == 0 ? 55207U : 55208U);
            const auto public_quotes = cohort == Cohort::public_validation
                                           ? ablation::market(family, seed, 256)
                                           : std::vector<Observation>{};
            const auto& quotes =
                cohort == Cohort::consumed_test ? ref.quotes_[k][f] : public_quotes;
            for (auto role : {Role::zero_mean, Role::complete, Role::fixed_sign,
                              Role::without_costs, Role::without_prudence}) {
                auto runner = ref.make_runner(role, family);
                const auto p = ref.policy(role, family), mean = role == Role::zero_mean ? 0U : 2U;
                const auto id = k * 750 + f * 375 + mean * 75 + 25 + p + 1;
                ablation::Row row{};
                for (const auto& q : quotes) {
                    row = runner->step(q);
                    const auto& a = row.account;
                    core << id << ',' << row.index << ',' << row.events << ',' << row.digest << ','
                         << a.cash.value << ',' << a.position.value << ',' << a.fees.value << ','
                         << a.pending_buy.value << ',' << a.pending_sell.value << ','
                         << row.target.value << ',' << row.suggested.value << ','
                         << row.equity.value << ',' << row.drawdown.value << ','
                         << row.absolute_inventory_ns << ',' << row.submits << ',' << row.fills
                         << ',' << row.cancel_replies << '\n';
                    const auto& o = runner->core().last_outcome();
                    const auto& t = o.target_policy;
                    const auto& projection = o.cost_policy.projected;
                    const auto raw =
                        forecast_imbalance(q, q.stamp.available, ref.config(role, family).forecast);
                    if (!raw)
                        throw std::runtime_error("reference forecast");
                    decisions << id << ',' << row.index << ',' << static_cast<unsigned>(role) << ','
                              << f << ',' << t.decision_id << ',' << t.current.value << ','
                              << t.candidate.value << ',' << t.target.value << ','
                              << static_cast<unsigned>(t.status) << ','
                              << static_cast<unsigned>(t.reason) << ',' << t.active_constraints
                              << ',' << t.created.value << ',' << t.evaluated.value << ','
                              << t.valid_until.value << ',' << t.horizon.value << ','
                              << raw.value.mean_change << ',' << raw.value.variance << ','
                              << raw.value.ambiguity << ',' << t.curvature << ',' << t.objective
                              << ',' << t.cost_per_asset << ',' << projection.entry << ','
                              << projection.readjustment << ',' << projection.exit << ','
                              << projection.borrow << ',' << projection.total << ','
                              << o.cost_source << ',' << o.cost_version << '\n';
                    ++rows;
                }
                const auto s = runner->summary(row);
                exposure[f][static_cast<std::size_t>(role)] += s.absolute_inventory_ns;
                const auto& cfg = ref.config(role, family);
                summary << id << ',' << seed << ',' << f << ',' << mean << ",100," << p << ','
                        << static_cast<unsigned>(cfg.decision_policy.variant) << ','
                        << static_cast<unsigned>(cfg.decision_policy.exposure_eighths) << ','
                        << s.cash.value << ',' << s.position.value << ',' << s.fees.value << ','
                        << s.pnl.value << ',' << s.max_drawdown.value << ','
                        << s.absolute_inventory_ns << ',' << s.turnover << ','
                        << s.closing_fee_reserve.value << ',' << s.gross_mid_pnl.value << ','
                        << s.spread_cost.value << ',' << s.digest << '\n';
                ++sessions;
            }
        }
    core.close();
    summary.close();
    decisions.close();
    if (cohort == Cohort::consumed_test) {
        if (file_hash(output / "core.csv") != ref.expected_core_ ||
            file_hash(output / "summary.csv") != ref.expected_summary_)
            throw std::runtime_error("consumed replay differs from 025");
    } else if (exposure != ref.validation_exposure_)
        throw std::runtime_error("public validation exposure differs");
    metadata << "{\"bundle_sha256\":\"" << ref.commitment_ << "\",\"producer_source\":\""
             << producer << "\",\"consumer_source\":\"" << source_hash << "\",\"consumer_build\":\""
             << build_contract_hash << "\",\"cohort\":\""
             << (cohort == Cohort::consumed_test ? "consumed_test" : "public_validation")
             << "\",\"sessions\":" << sessions << ",\"rows\":" << rows
             << ",\"new_statistical_confirmation\":false,\"market_qualification\":false,"
                "\"advantage_beyond_exposure_demonstrated\":false}\n";
}
} // namespace research::target_reference
