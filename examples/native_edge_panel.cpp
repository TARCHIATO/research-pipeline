#include "research/build.hpp"
#include "research/native_edge.hpp"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <type_traits>
#include <vector>
using namespace research;
namespace ne = native_edge;
namespace ns = native_scenario;
namespace {
constexpr Time epoch{3000000000000ULL};
constexpr std::string_view parent_sha =
    "fff380fcb28664eac28ff225fff270a56e0eccee12f19d4146a599ed9820585c";
std::string read(const std::filesystem::path& p, std::uint64_t cap = 16777216) {
    if (std::filesystem::file_size(p) > cap)
        throw std::runtime_error("edge input bound");
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("edge input missing");
    return {std::istreambuf_iterator<char>(f), {}};
}
std::string hash(std::string_view s) {
    return provenance::hex(provenance::sha256(s));
}
std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> v;
    std::size_t pos{};
    while (true) {
        const auto next = s.find(sep, pos);
        v.push_back(s.substr(pos, next == s.npos ? s.size() - pos : next - pos));
        if (next == s.npos)
            return v;
        pos = next + 1;
    }
}
template <class T> T number(std::string_view s) {
    T v{};
    if constexpr (std::is_floating_point_v<T>) {
        std::istringstream stream{std::string(s)};
        stream.imbue(std::locale::classic());
        stream >> std::noskipws >> v;
        if (!stream || !stream.eof())
            throw std::runtime_error("edge CSV floating numeric");
    } else {
        const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec != std::errc{} || end != s.data() + s.size())
            throw std::runtime_error("edge CSV numeric");
    }
    return v;
}

struct Row {
    bool known{};
    ne::Prediction p{};
};
std::vector<Row> parse(std::string_view text) {
    const auto lines = split(text, '\n');
    if (lines.size() != 10002 || !lines.back().empty())
        throw std::runtime_error("edge CSV row count");
    const auto header = split(lines[0], ',');
    if (header.size() != 58 || header[0] != "tick" || header[1] != "intent_at" ||
        header[3] != "forecast_known" || header[4] != "status" || header[21] != "mean" ||
        header[22] != "ambiguity" || header[23] != "variance")
        throw std::runtime_error("edge CSV schema");
    std::vector<Row> out;
    out.reserve(10000);
    for (unsigned n = 0; n < 10000; ++n) {
        const auto c = split(lines[n + 1], ',');
        if (c.size() != 58 || number<unsigned>(c[0]) != ns::warmup + n)
            throw std::runtime_error("edge CSV sequence");
        Row r{};
        const auto status = number<unsigned>(c[4]), known = number<unsigned>(c[3]);
        if (known > 1 || (status != 0 && status != 13) || (status == 0 && !known))
            throw std::runtime_error("edge CSV support");
        r.known = status == 0;
        r.p = {{number<std::uint64_t>(c[1])},
               number<double>(c[21]),
               number<double>(c[23]),
               number<double>(c[22])};
        if (r.p.at.value != epoch.value + (ns::warmup + n) * ns::cadence + 205)
            throw std::runtime_error("edge preintent clock");
        out.push_back(r);
    }
    return out;
}
void write(const std::filesystem::path& p, std::string_view b) {
    std::ofstream f(p, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    f.close();
    if (!f)
        throw std::runtime_error("edge write");
}
std::string design(const std::filesystem::path& in) {
    const auto receipt = read(in / "delivery_integrity.json");
    if (hash(receipt) != parent_sha)
        throw std::runtime_error("edge parent070 binding");
    std::string d =
        "RPNATIVEEDGEPANEL071\nsource " + std::string(source_hash) + "\nbuild " +
        build_contract_hash + "\nparent070 " + std::string(parent_sha) + "\n" +
        std::string(ne::contract) +
        "public_ordinal1_epoch3000000000000 families0_1_2 fixed27cells no_actor_rerun\n";
    for (unsigned f = 0; f < 3; ++f) {
        const std::string name =
            "public-release/family-" + std::to_string(f) + "-policy-2/decisions.csv";
        const auto bytes = read(in / name);
        const auto sha = hash(bytes);
        if (receipt.find("\"" + name + "\": \"" + sha + "\"") == receipt.npos)
            throw std::runtime_error("edge input membership");
        (void)parse(bytes);
        d += name + " " + sha + "\n";
    }
    return d;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 4)
            return 2;
        const std::string command = argv[1];
        const std::filesystem::path out = argv[2], inputs = argv[3];
        const auto frozen = design(inputs);
        if (command == "prepare") {
            if (std::filesystem::exists(out))
                throw std::runtime_error("edge fresh output required");
            std::filesystem::create_directories(out);
            write(out / "design.txt", frozen);
            write(out / "design.sha256", hash(frozen) + "\n");
            return 0;
        }
        if (command != "run" || read(out / "design.txt") != frozen ||
            read(out / "design.sha256") != hash(frozen) + "\n" ||
            std::filesystem::exists(out / "metrics.csv"))
            throw std::runtime_error("edge changed or repeated design");
        std::ofstream metrics(out / "metrics.csv");
        metrics.imbue(std::locale::classic());
        metrics << std::setprecision(17)
                << "family,latency_ms,fee,defined,probe_defined,gate_defined,supported,probes,wins,"
                   "gated,gated_wins,bias,mse,zero_mse,signed_mid,quoted_cost,net,gated_net\n";
        std::ofstream counts(out / "counts.csv");
        counts
            << "family,quotes,requested,available,common_available,excluded,mature,quotes_sha256\n";
        for (unsigned f = 0; f < 3; ++f) {
            const auto rows = parse(read(inputs / ("public-release/family-" + std::to_string(f) +
                                                   "-policy-2/decisions.csv")));
            ns::Generator source({static_cast<ns::Family>(f), 1, epoch});
            ne::Collector collector(epoch);
            provenance::Sha256 digest;
            for (unsigned n = 0; n < ns::total; ++n) {
                const auto q = source.next();
                if (!q)
                    throw std::runtime_error("edge source failed");
                const auto raw = ns::encode(q.value);
                if (!raw)
                    throw std::runtime_error("edge quote codec");
                (void)digest.update({reinterpret_cast<const std::uint8_t*>(raw.value.bytes.data()),
                                     raw.value.size});
                const auto* p = q.value.segment == ns::Segment::score && rows[n - ns::warmup].known
                                    ? &rows[n - ns::warmup].p
                                    : nullptr;
                if (collector.observe(q.value, p) != Status::ok)
                    throw std::runtime_error("edge collector failed");
            }
            const auto m = collector.finish();
            if (source.next() || m.status != Status::ok)
                throw std::runtime_error("edge incomplete case");
            for (unsigned l = 0; l < 3; ++l)
                for (unsigned fee = 0; fee < 3; ++fee) {
                    const auto& c = m.cells[l * 3 + fee];
                    metrics << f << ',' << ne::latencies[l] << ',' << ne::fees[fee] << ','
                            << c.defined << ',' << c.probe_defined << ',' << c.gate_defined << ','
                            << c.supported << ',' << c.probes << ',' << c.wins << ',' << c.gated
                            << ',' << c.gated_wins << ',' << c.bias << ',' << c.mse << ','
                            << c.zero_mse << ',' << c.signed_mid << ',' << c.quoted_cost << ','
                            << c.net << ',' << c.gated_net << '\n';
                }
            counts << f << ',' << m.quotes << ',' << m.requested << ',' << m.available << ','
                   << m.common_available << ',' << m.excluded << ',' << m.mature << ','
                   << provenance::hex(digest.finish()) << '\n';
            std::cout << "family " << f << " complete\n";
        }
        metrics.close();
        counts.close();
        if (!metrics || !counts)
            throw std::runtime_error("edge output failed");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
