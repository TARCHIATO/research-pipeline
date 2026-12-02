#include "research/build.hpp"
#include "research/native_calibration.hpp"
#include "research/native_training.hpp"
#include "research/odd_forecast.hpp"
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <type_traits>
#include <vector>
using namespace research;
namespace of = odd_forecast;
namespace nt = native_training;
namespace nc = native_calibration;
namespace ns = native_scenario;
namespace {
constexpr Time epoch{3000000000000ULL};
constexpr std::string_view receipt068 =
                               "9b5ac7d7b8505b4ab636805d04601b72b362dcd602905b29b4d0fb812230266b",
                           receipt069 =
                               "c5277a76d23aa756fc42450d462f8603188e848715d50d7bac42e6bafb280d9a",
                           envelope =
                               "2b1731f5f919d59ec26caba8630ce0131c5f51cf98bed2034b2b7f2d62f395f9";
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

void insist(bool b, const char* m) {
    if (!b)
        throw std::runtime_error(m);
}
void write(const std::filesystem::path& p, std::string_view b) {
    std::ofstream f(p, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    f.close();
    insist(static_cast<bool>(f), "odd write");
}
struct Inputs {
    std::array<std::filesystem::path, 12> paths{};
    std::string original, design;
};
Inputs inputs(const std::filesystem::path& train, const std::filesystem::path& score) {
    Inputs x{};
    const auto receipt = read(train / "delivery_integrity.json");
    insist(hash(receipt) == receipt068, "odd068 receipt");
    const auto second = read(score / "delivery_integrity.json");
    insist(hash(second) == receipt069, "odd069 receipt");
    x.design = "RPODDPANEL072\nsource " + std::string(source_hash) + "\nbuild " +
               build_contract_hash + "\n" + std::string(of::contract) +
               "\nphysical_rows106800 ridge.001 version72 horizon1s latency100ms train_only "
               "original_baseline_refit_exact before_evaluation "
               "three_known_public_ordinal1_cases_no_actor_run_no_selection\n";
    for (const auto& file :
         std::filesystem::directory_iterator(train / "public-release/session/artifacts")) {
        std::ifstream head(file.path(), std::ios::binary);
        char magic[8]{};
        head.read(magic, 8);
        if (std::string_view(magic, 8) != "RPTD063\n")
            continue;
        const auto b = read(file.path());
        const auto relative = "public-release/session/artifacts/" + file.path().filename().string();
        insist(hash(b) == file.path().filename().string() &&
                   receipt.find("\"" + relative + "\": \"" + hash(b) + "\"") != receipt.npos,
               "odd training membership");
        const auto c = nt::decode_case(b);
        insist(c.info.id.family < 3 && c.info.id.ordinal < 4, "odd training case");
        const auto index = c.info.id.family * 4 + c.info.id.ordinal;
        insist(x.paths[index].empty(), "odd duplicate case");
        x.paths[index] = file.path();
    }
    for (const auto& p : x.paths) {
        insist(!p.empty(), "odd missing training case");
        x.design += "case " + p.filename().string() + "\n";
    }
    const auto e = read(train / "public-release/session/artifacts" / std::string(envelope));
    insist(hash(e) == envelope, "odd baseline envelope");
    const auto fit = nt::decode_fit(e);
    x.original = fit.model;
    insist(provenance::hex(fit.proof.rows) ==
               "07c09bfb24587f1670863cf3742e1b27aacae6d634905264512735c9f58d2e85",
           "odd row binding");
    for (unsigned f = 0; f < 3; ++f) {
        const auto name = "public-release/family-" + std::to_string(f) + "-policy-2/score.csv";
        const auto b = read(score / name);
        insist(second.find("\"" + name + "\": \"" + hash(b) + "\"") != second.npos,
               "odd score membership");
        x.design += name + " " + hash(b) + "\n";
    }
    x.design += "baseline " + hash(x.original) + "\n";
    return x;
}
std::vector<data::LabelRow> training(const Inputs& x, const std::filesystem::path& out) {
    std::vector<data::LabelRow> rows;
    rows.reserve(106800);
    provenance::Sha256 digest;
    constexpr std::string_view prefix = "RPTRAINROWS063\n";
    (void)digest.update({reinterpret_cast<const std::uint8_t*>(prefix.data()), prefix.size()});
    std::ofstream stream(out / "train_features.csv");
    stream.imbue(std::locale::classic());
    stream << std::setprecision(17) << "x0,x1,x2,x3,y\n";
    for (const auto& path : x.paths) {
        const auto b = read(path);
        const auto view = nt::decode_case(b);
        for (unsigned n = 0; n < 8900; ++n) {
            const auto raw = view.records.substr(n * 767, 767);
            (void)digest.update({reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size()});
            const auto sample = nt::decode_sample(raw);
            rows.push_back(sample.row);
            const auto v = data::feature_vector(sample.row.request.features);
            insist(static_cast<bool>(v), "odd feature");
            for (auto value : v.value)
                stream << value << ',';
            stream << static_cast<double>(sample.row.mid_change_twice) / 2000000 << '\n';
        }
    }
    insist(rows.size() == 106800 &&
               provenance::hex(digest.finish()) ==
                   "07c09bfb24587f1670863cf3742e1b27aacae6d634905264512735c9f58d2e85",
           "odd row stream");
    stream.close();
    insist(static_cast<bool>(stream), "odd train export");
    return rows;
}
struct Feature {
    data::FeatureState state{};
    bool expected{};
    nc::Prediction prediction{};
};
std::vector<Feature> features(const std::filesystem::path& score, unsigned family) {
    const auto b =
        read(score / ("public-release/family-" + std::to_string(family) + "-policy-2/score.csv"));
    const auto lines = split(b, '\n');
    insist(lines.size() == 10002 && lines.back().empty(), "odd score rows");
    const auto h = split(lines[0], ',');
    insist(h.size() == 25 && h[21] == "x0" && h[6] == "eligible", "odd score schema");
    std::vector<Feature> out;
    out.reserve(10000);
    for (unsigned i = 0; i < 10000; ++i) {
        const auto c = split(lines[i + 1], ',');
        insist(c.size() == 25 && number<unsigned>(c[0]) == ns::warmup + i &&
                   number<unsigned>(c[20]) == 1,
               "odd feature index");
        Feature a{};
        auto& f = a.state;
        f.quote = {{{1, 1, 1},
                    number<std::uint64_t>(c[18]),
                    {number<std::uint64_t>(c[1]) - 205},
                    {number<std::uint64_t>(c[1])},
                    Quality::valid,
                    false},
                   {number<std::int64_t>(c[2]) * 10000},
                   {number<std::int64_t>(c[3]) * 10000},
                   {number<std::int64_t>(c[4])},
                   {number<std::int64_t>(c[5])}};
        f.computed = {number<std::uint64_t>(c[17])};
        f.valid_until = {number<std::uint64_t>(c[16])};
        f.spread = {f.quote.ask.value - f.quote.bid.value};
        f.spread_ticks = {f.spread.value / 10000};
        f.imbalance = number<double>(c[21]);
        f.imbalance_known = true;
        f.status = Status::ok;
        f.ofi_event = {static_cast<std::int64_t>(
            std::llround(number<double>(c[23]) *
                         static_cast<double>(f.quote.bid_size.value + f.quote.ask_size.value)))};
        const auto v = data::feature_vector(f);
        insist(static_cast<bool>(v), "odd restored features");
        for (unsigned j = 0; j < 4; ++j)
            insist(std::abs(v.value[j] - number<double>(c[21 + j])) < 1e-12,
                   "odd feature reconstruction");
        a.expected = number<unsigned>(c[6]) == 1;
        a.prediction = {number<double>(c[9]), number<double>(c[10]), number<double>(c[11]),
                        number<double>(c[12]), number<double>(c[13])};
        out.push_back(a);
    }
    return out;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 5)
            return 2;
        const std::string command = argv[1];
        const std::filesystem::path out = argv[2], train = argv[3], score = argv[4];
        const auto bound = inputs(train, score);
        if (command == "prepare") {
            insist(!std::filesystem::exists(out), "odd fresh output");
            std::filesystem::create_directories(out);
            write(out / "design.txt", bound.design);
            write(out / "design.sha256", hash(bound.design) + "\n");
            return 0;
        }
        insist(read(out / "design.txt") == bound.design &&
                   read(out / "design.sha256") == hash(bound.design) + "\n",
               "odd changed design");
        if (command == "train") {
            insist(!std::filesystem::exists(out / "train_features.csv"), "odd repeated fit");
            const auto rows = training(bound, out);
            auto c = native_design::training_config(0);
            const auto base = learning::fit(rows, c);
            insist(base && learning::encode_model(base.value) == bound.original,
                   "odd original refit differs");
            c.version = 72;
            const auto model = of::fit(rows, c);
            insist(static_cast<bool>(model), "odd candidate fit failed");
            const auto bytes = of::encode(model.value);
            write(out / "baseline.model", bound.original);
            write(out / "odd.model", bytes);
            write(out / "fit.sha256", hash(bound.original) + " " + hash(bytes) + "\n");
            return 0;
        }
        insist(command == "evaluate" && !std::filesystem::exists(out / "metrics.csv"),
               "odd repeated evaluation");
        const auto baseline = read(out / "baseline.model"), candidate = read(out / "odd.model");
        insist(baseline == bound.original &&
                   read(out / "fit.sha256") == hash(baseline) + " " + hash(candidate) + "\n",
               "odd fit freeze");
        const auto base = learning::decode_model(baseline), odd = of::decode(candidate);
        insist(base && odd && odd.value.config.version == 72, "odd model decode");
        std::ofstream metrics(out / "metrics.csv");
        metrics.imbue(std::locale::classic());
        metrics << std::setprecision(17)
                << "family,model,available,mature,supported,unmature,defined,zero_mse,bias,mse,"
                   "variance,pinball10,pinball50,pinball90,inside80\n";
        std::ofstream prediction(out / "predictions.csv");
        prediction.imbue(std::locale::classic());
        prediction << std::setprecision(17)
                   << "family,tick,model,status,mean,variance,q10,q50,q90\n";
        for (unsigned family = 0; family < 3; ++family) {
            const auto fs = features(score, family);
            ns::Generator gen({static_cast<ns::Family>(family), 1, epoch});
            std::array<nc::Collector, 2> collect{nc::Collector(epoch), nc::Collector(epoch)};
            for (unsigned n = 0; n < ns::total; ++n) {
                const auto q = gen.next();
                insist(static_cast<bool>(q), "odd source");
                for (unsigned k = 0; k < 2; ++k) {
                    nc::Prediction p{};
                    const nc::Prediction* ptr = nullptr;
                    if (q.value.segment == ns::Segment::score) {
                        const auto& f = fs[n - ns::warmup];
                        insist(f.state.quote.stamp.available == q.value.available &&
                                   f.state.quote.bid.value == q.value.bid * 10000 &&
                                   f.state.quote.ask.value == q.value.ask * 10000 &&
                                   f.state.quote.bid_size.value ==
                                       static_cast<std::int64_t>(q.value.bid_size) &&
                                   f.state.quote.ask_size.value ==
                                       static_cast<std::int64_t>(q.value.ask_size),
                               "odd quote mismatch");
                        const auto forecast =
                            k ? of::predict(odd.value, f.state, q.value.available)
                              : learning::predict(base.value, f.state, q.value.available);
                        if (!k) {
                            insist(static_cast<bool>(forecast) == f.expected,
                                   "odd baseline support differs");
                            if (forecast)
                                insist(forecast.value.mean == f.prediction.mean &&
                                           forecast.value.variance == f.prediction.variance &&
                                           forecast.value.q10 == f.prediction.q10 &&
                                           forecast.value.q50 == f.prediction.q50 &&
                                           forecast.value.q90 == f.prediction.q90,
                                       "odd baseline prediction differs");
                        }
                        if (forecast) {
                            p = {forecast.value.mean, forecast.value.variance, forecast.value.q10,
                                 forecast.value.q50, forecast.value.q90};
                            ptr = &p;
                        } else
                            insist(forecast.status == Status::unavailable,
                                   "odd unexpected forecast failure");
                        prediction << family << ',' << q.value.tick << ',' << k << ','
                                   << static_cast<unsigned>(forecast.status) << ',' << p.mean << ','
                                   << p.variance << ',' << p.q10 << ',' << p.q50 << ',' << p.q90
                                   << '\n';
                    }
                    insist(collect[k].observe(q.value, ptr) == Status::ok,
                           "odd calibration failed");
                }
            }
            for (unsigned k = 0; k < 2; ++k) {
                const auto m = collect[k].finish();
                insist(m.status == Status::ok, "odd incomplete calibration");
                metrics << family << ',' << k << ',' << m.available << ',' << m.mature << ','
                        << m.supported << ',' << m.unmature << ',' << m.defined << ','
                        << m.zero_mse_supported << ',' << m.bias << ',' << m.mse << ','
                        << m.variance << ',' << m.pinball10 << ',' << m.pinball50 << ','
                        << m.pinball90 << ',' << m.inside80 << '\n';
            }
            std::cout << "family " << family << " complete\n";
        }
        metrics.close();
        prediction.close();
        insist(static_cast<bool>(metrics) && static_cast<bool>(prediction), "odd output");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
