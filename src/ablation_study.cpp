#include "research/ablation.hpp"
#include "research/build.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <unistd.h>
namespace research::ablation {
namespace {
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("read " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const std::filesystem::path& p, std::string_view s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
    if (!f)
        throw std::runtime_error("write " + p.string());
}
std::string name(unsigned m, unsigned fee, unsigned p) {
    return "configs/m" + std::to_string(m) + "f" + std::to_string(fee) + "p" + std::to_string(p) +
           ".bin";
}
DecisionPolicy policy(unsigned p) {
    if (p == 0)
        return {};
    if (p > 24)
        throw std::invalid_argument("policy");
    const auto v = (p - 1) / 8 + 1, g = (p - 1) % 8 + 1;
    return {static_cast<DecisionVariant>(v), {v == 1 ? 8 : 0}, static_cast<std::uint8_t>(g)};
}
Config config(unsigned m, unsigned fee, unsigned p, std::size_t n) {
    Config c{};
    c.points = n;
    c.mean = static_cast<MeanCase>(m);
    c.fee_per_asset = {fee};
    c.selection = policy(p);
    return c;
}
std::size_t points(const std::filesystem::path& d, std::size_t n) {
    if (read(d / "points.txt") != std::to_string(n) + "\n" || n < 64 || n > 512)
        throw std::runtime_error("points mismatch");
    return n;
}
struct Result {
    Summary summary;
    std::uint64_t exposure{};
};
template <class Emit> Result run(const std::vector<Observation>& q, Config c, Emit emit) {
    Runner r(c);
    Row last{};
    for (auto o : q) {
        last = r.step(o);
        emit(last);
    }
    auto s = r.summary(last);
    return {s, s.absolute_inventory_ns};
}
} // namespace
std::string protocol() {
    return R"(ABLATION025
C01-05 technical synthetic experiment; no market Sharpe or general confirmation.
Two known families: informative book, null price. One public Markov book sign, nominal persistence rho=.9.
Mid increments: 200 micro currency times previous sign (informative only), plus symmetric +/-400 micro noise.
Book sizes: 3000/1000 or 1000/3000; half spread10 micro; cadence100000ns.
Five causal mean cases: zero, quarter nominal mean, nominal mean, eight times nominal mean, inverted nominal mean.
Nominal delayed mean = 200 micro * sign * sum_{j=2}^{11} rho^j, derived from public recipe, not future prices.
Horizon1000000ns; latency200000ns; variance proxy .000002; ambiguity .0003; gamma200.
Cash1000; position8; notional900; child4; participation.1; short8; margins100%; stress1%; loss budget5.
Real fees per asset per side:10,100,300 micro. Costs in objective include entry and terminal exit.
Four decision rules: complete, fixed sign size8, without objective costs, without ambiguity.
Main complete uses gain8/8. Each of three controls is resimulated with target gains1/8..8/8.
All variants retain the same real fees, quotes, risk, venue and account logic. Scaling is applied to target before tracking; nearest admissible quantum, ties minimum turnover then absolute inventory.
One delayed IOC at a time; full touch fills, same cancel delay, earlier original command wins ties. No impact/passive queue.
Inventory terminal valued at bid/ask minus closing fee, not an executed terminal fill.
Validation public seeds55207,55208: choose gain by smallest absolute difference of aggregate integrated absolute inventory from complete, ties smaller gain. Never use validation PnL.
Selection frozen before reading heldout seeds. Test match flag requires nonzero complete exposure and ratio[.9,1.1]. Otherwise retain as unmatched/inactive; never scale PnL after simulation.
Primary cell: informative family, nominal mean, fee100. All other cells are declared sensitivities. No test-based policy selection.
Eight new heldout seeds shared across all variants. Ticks/cells/builds are not independent replications; one seed path is a unit. Ratio mean/session SD is nonannualized descriptive only.
No parameter retuning after opening; known generator families remain development assumptions. E01/G2 remain open.
)";
}
void prepare(const std::filesystem::path& d, std::size_t n) {
    if (std::filesystem::exists(d) || n < 64 || n > 512)
        throw std::runtime_error("new output required");
    std::filesystem::create_directories(d / "configs");
    write(d / "points.txt", std::to_string(n) + "\n");
    write(d / "protocol.txt", protocol());
    for (unsigned m = 0; m < 5; ++m)
        for (unsigned fee : {10U, 100U, 300U})
            for (unsigned p = 0; p < 25; ++p) {
                auto image = encode_config(configuration(config(m, fee, p, n)));
                if (!image)
                    throw std::runtime_error("config encode");
                std::ofstream f(d / name(m, fee, p), std::ios::binary);
                f.write(reinterpret_cast<const char*>(image.value.bytes.data()),
                        static_cast<std::streamsize>(image.value.size));
                if (!f)
                    throw std::runtime_error("config write");
            }
}
void validate(const std::filesystem::path& d, std::size_t n) {
    (void)points(d, n);
    if (std::filesystem::exists(d / "selection.csv") || std::filesystem::exists(d / ".opened"))
        throw std::runtime_error("already validated");
    std::ofstream out(d / "validation_exposure.csv"), sel(d / "selection.csv");
    out << "family,mean,fee,policy,exposure\n";
    sel << "family,mean,fee,variant,policy,baseline_exposure,control_exposure\n";
    for (unsigned family = 0; family < 2; ++family)
        for (unsigned m = 0; m < 5; ++m)
            for (unsigned fee : {10U, 100U, 300U}) {
                std::array<std::uint64_t, 25> exposure{};
                for (auto seed : {55207ULL, 55208ULL}) {
                    const auto q = market(static_cast<Family>(family), seed, n);
                    for (unsigned p = 0; p < 25; ++p)
                        exposure[p] += run(q, config(m, fee, p, n), [](const Row&) {}).exposure;
                }
                for (unsigned p = 0; p < 25; ++p)
                    out << family << ',' << m << ',' << fee << ',' << p << ',' << exposure[p]
                        << '\n';
                for (unsigned v = 1; v <= 3; ++v) {
                    unsigned best = 1 + (v - 1) * 8;
                    auto distance = [&](unsigned p) {
                        return exposure[p] > exposure[0] ? exposure[p] - exposure[0]
                                                         : exposure[0] - exposure[p];
                    };
                    for (unsigned p = best + 1; p <= v * 8; ++p)
                        if (distance(p) < distance(best))
                            best = p;
                    sel << family << ',' << m << ',' << fee << ',' << v << ',' << best << ','
                        << exposure[0] << ',' << exposure[best] << '\n';
                }
            }
    if (!out || !sel)
        throw std::runtime_error("validation write");
}
void evaluate(const std::filesystem::path& d, std::size_t n) {
    (void)points(d, n);
    const int fd = ::open((d / ".opened").c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        throw std::runtime_error("test already opened or unavailable");
    if (::write(fd, "consumed\n", 9) != 9 || ::fsync(fd) != 0) {
        ::close(fd);
        throw std::runtime_error("open fence sync");
    }
    ::close(fd);
    const int parent = ::open(d.c_str(), O_RDONLY | O_DIRECTORY);
    if (parent < 0)
        throw std::runtime_error("open fence directory");
    const auto synced = ::fsync(parent);
    ::close(parent);
    if (synced != 0)
        throw std::runtime_error("open fence directory sync");
    // Freeze metadata is verified before reading the seed payload. Errors consume the test.
    if (read(d / "source.txt") != std::string(source_hash) + "\n" ||
        read(d / "build.txt") != std::string(build_contract_hash) + "\n" ||
        read(d / "protocol.txt") != protocol())
        throw std::runtime_error("frozen producer mismatch");
    std::istringstream frozen(read(d / "freeze.sha256"));
    std::string hash, file;
    std::size_t entries{};
    while (frozen >> hash >> file) {
        if (file.find("..") != std::string::npos || std::filesystem::path(file).is_absolute() ||
            provenance::hex(provenance::sha256(read(d / file))) != hash)
            throw std::runtime_error("freeze mismatch");
        ++entries;
    }
    if (entries != 383)
        throw std::runtime_error("freeze inventory");
    const auto seedtext = read(d / "reserved.seeds");
    if (provenance::hex(provenance::sha256(seedtext)) + "\n" != read(d / "reserved.commitment"))
        throw std::runtime_error("seed commitment");
    std::istringstream seedsin(seedtext);
    std::vector<std::uint64_t> seeds;
    std::uint64_t seed{};
    while (seedsin >> seed)
        seeds.push_back(seed);
    std::istringstream exclusions(read(d / "excluded.seeds"));
    std::set<std::uint64_t> excluded;
    std::uint64_t item{};
    while (exclusions >> item)
        excluded.insert(item);
    for (auto x : seeds)
        if (excluded.contains(x))
            throw std::runtime_error("reserved seed reused");
    auto sorted = seeds;
    std::sort(sorted.begin(), sorted.end());
    if (seeds.size() != 8 || sorted.front() == 0 ||
        std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        throw std::runtime_error("seed set");
    std::map<std::tuple<unsigned, unsigned, unsigned, unsigned>, unsigned> selected;
    std::istringstream selection(read(d / "selection.csv"));
    std::string line;
    std::getline(selection, line);
    while (std::getline(selection, line)) {
        std::replace(line.begin(), line.end(), ',', ' ');
        std::istringstream s(line);
        unsigned f{}, m{}, fee{}, v{}, p{};
        s >> f >> m >> fee >> v >> p;
        selected[{f, m, fee, v}] = p;
    }
    if (selected.size() != 90)
        throw std::runtime_error("selection rows");
    std::ofstream traces(d / "trace.csv"), summaries(d / "summary.csv"), paired(d / "paired.csv"),
        quotes(d / "market.csv");
    traces << "run,index,events,digest,cash,position,fees,pending_buy,pending_sell,target,"
              "suggested,equity,drawdown,exposure,submits,fills,cancels\n";
    summaries << "run,seed,family,mean,fee,policy,variant,gain,cash,position,fees,pnl,drawdown,"
                 "exposure,turnover,closing,gross,spread,digest\n";
    paired << "seed,family,mean,fee,variant,policy,baseline_pnl,control_pnl,delta_pnl,baseline_dd,"
              "control_dd,delta_dd,baseline_exposure,control_exposure,matched\n";
    quotes << "seed,family,index,time,bid,ask,bid_size,ask_size\n";
    std::uint64_t id{};
    for (auto value : seeds)
        for (unsigned family = 0; family < 2; ++family) {
            const auto q = market(static_cast<Family>(family), value, n);
            for (std::size_t k = 0; k < q.size(); ++k) {
                auto o = q[k];
                quotes << value << ',' << family << ',' << k << ',' << o.stamp.available.value
                       << ',' << o.bid.value << ',' << o.ask.value << ',' << o.bid_size.value << ','
                       << o.ask_size.value << '\n';
            }
            for (unsigned m = 0; m < 5; ++m)
                for (unsigned fee : {10U, 100U, 300U}) {
                    std::array<Summary, 25> results{};
                    for (unsigned p = 0; p < 25; ++p) {
                        ++id;
                        const auto cfg = config(m, fee, p, n);
                        auto expected = encode_config(configuration(cfg));
                        const auto image = read(d / name(m, fee, p));
                        if (image !=
                            std::string(reinterpret_cast<const char*>(expected.value.bytes.data()),
                                        expected.value.size))
                            throw std::runtime_error("config drift");
                        auto result = run(q, cfg, [&](const Row& x) {
                            traces
                                << id << ',' << x.index << ',' << x.events << ',' << x.digest << ','
                                << x.account.cash.value << ',' << x.account.position.value << ','
                                << x.account.fees.value << ',' << x.account.pending_buy.value << ','
                                << x.account.pending_sell.value << ',' << x.target.value << ','
                                << x.suggested.value << ',' << x.equity.value << ','
                                << x.drawdown.value << ',' << x.absolute_inventory_ns << ','
                                << x.submits << ',' << x.fills << ',' << x.cancel_replies << '\n';
                        });
                        const auto& s = result.summary;
                        results[p] = s;
                        summaries << id << ',' << value << ',' << family << ',' << m << ',' << fee
                                  << ',' << p << ',' << static_cast<unsigned>(cfg.selection.variant)
                                  << ',' << static_cast<unsigned>(cfg.selection.exposure_eighths)
                                  << ',' << s.cash.value << ',' << s.position.value << ','
                                  << s.fees.value << ',' << s.pnl.value << ','
                                  << s.max_drawdown.value << ',' << s.absolute_inventory_ns << ','
                                  << s.turnover << ',' << s.closing_fee_reserve.value << ','
                                  << s.gross_mid_pnl.value << ',' << s.spread_cost.value << ','
                                  << s.digest << '\n';
                    }
                    for (unsigned v = 1; v <= 3; ++v) {
                        const auto p = selected.at({family, m, fee, v});
                        const auto& b = results[0];
                        const auto& c = results[p];
                        const bool match =
                            b.absolute_inventory_ns > 0 &&
                            10 * c.absolute_inventory_ns >= 9 * b.absolute_inventory_ns &&
                            10 * c.absolute_inventory_ns <= 11 * b.absolute_inventory_ns;
                        paired << value << ',' << family << ',' << m << ',' << fee << ',' << v
                               << ',' << p << ',' << b.pnl.value << ',' << c.pnl.value << ','
                               << b.pnl.value - c.pnl.value << ',' << b.max_drawdown.value << ','
                               << c.max_drawdown.value << ','
                               << b.max_drawdown.value - c.max_drawdown.value << ','
                               << b.absolute_inventory_ns << ',' << c.absolute_inventory_ns << ','
                               << match << '\n';
                    }
                }
        }
    if (!traces || !summaries || !paired || !quotes)
        throw std::runtime_error("study output");
}
} // namespace research::ablation
