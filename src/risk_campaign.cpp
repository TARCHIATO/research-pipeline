#include "research/risk_campaign.hpp"
#include "../scenarios/shock_fixture.hpp"
#include "research/sha256.hpp"
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
namespace research::risk_campaign {
namespace {
using Fs = std::filesystem::path;
std::string hash(std::string_view s) {
    return provenance::hex(provenance::sha256(s));
}
bool hex(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == s.npos;
}
std::string read(const Fs& p, std::size_t limit = 1048576) {
    if (!std::filesystem::is_regular_file(p) || std::filesystem::is_symlink(p))
        throw std::runtime_error("regular file required");
    const auto n = std::filesystem::file_size(p);
    if (n > limit)
        throw std::runtime_error("file capacity");
    std::string s(static_cast<std::size_t>(n), '\0');
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    if (n)
        f.read(s.data(), static_cast<std::streamsize>(n));
    return s;
}
void write_new(const Fs& p, std::string_view s) {
    const auto fd = ::open(p.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0)
        throw std::runtime_error("exclusive create " + p.string());
    std::size_t at{};
    while (at < s.size()) {
        const auto n = ::write(fd, s.data() + at, s.size() - at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ::close(fd);
            throw std::runtime_error("write");
        }
        at += static_cast<std::size_t>(n);
    }
    const auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("file sync");
}
std::ofstream csv(const Fs& p) {
    write_new(p, "");
    std::ofstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    f.imbue(std::locale::classic());
    return f;
}
void sync(std::ofstream& f, const Fs& p) {
    f.flush();
    f.close();
    const auto fd = ::open(p.c_str(), O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("sync open");
    const auto a = ::fsync(fd), b = ::close(fd);
    if (a || b)
        throw std::runtime_error("sync");
}
std::string role_text(Role r) {
    if (r == Role::public_fixture)
        return "public_fixture\n";
    if (r == Role::reserved_synthetic)
        return "reserved_synthetic\n";
    throw std::runtime_error("role");
}
std::string prepared(std::string_view role, std::string_view commitment) {
    return hash(protocol() + std::string(role) + std::string(commitment));
}
std::string freeze_text(const Identity& id, std::string_view role, std::string_view seed_hash) {
    if (!hex(id.source) || !hex(id.build) || !hex(id.executable) || !hex(seed_hash))
        throw std::runtime_error("identity");
    return "RPSHOCKFREEZE001\nsource " + id.source + "\nbuild " + id.build + "\nexecutable " +
           id.executable + "\nrole " + std::string(role) + "protocol " + hash(protocol()) +
           "\nseeds " + std::string(seed_hash) + "\n";
}
struct Frozen {
    Identity id;
    std::string role, seed_hash, commitment;
};
Frozen load(const Fs& dir, std::string_view expected) {
    if (!hex(expected))
        throw std::runtime_error("external commitment required");
    const auto text = read(dir / "freeze.manifest");
    if (hash(text) != expected || read(dir / "frozen.ok") != std::string(expected) + '\n')
        throw std::runtime_error("freeze commitment");
    std::istringstream f(text);
    f.imbue(std::locale::classic());
    std::string magic, key, role, protocol_hash;
    Frozen out{};
    std::getline(f, magic);
    if (magic != "RPSHOCKFREEZE001" || !(f >> key >> out.id.source) || key != "source" ||
        !(f >> key >> out.id.build) || key != "build" || !(f >> key >> out.id.executable) ||
        key != "executable" || !(f >> key >> role) || key != "role" ||
        !(f >> key >> protocol_hash) || key != "protocol" || !(f >> key >> out.seed_hash) ||
        key != "seeds")
        throw std::runtime_error("manifest fields");
    out.role = role + '\n';
    out.commitment = expected;
    if ((out.role != role_text(Role::public_fixture) &&
         out.role != role_text(Role::reserved_synthetic)) ||
        text != freeze_text(out.id, out.role, out.seed_hash) ||
        read(dir / "protocol.txt") != protocol() || read(dir / "role.txt") != out.role ||
        read(dir / "seed.commit") != out.seed_hash + '\n' ||
        read(dir / "prepared.ok") != prepared(out.role, out.seed_hash) + '\n' ||
        file_sha256(dir / "source-manifest.sha256") != out.id.source)
        throw std::runtime_error("frozen payload");
    return out;
}
Seeds seeds(const Fs& dir, const Frozen& f) {
    const auto s = read(dir / "reserved.seeds", 1024);
    if (hash(s) != f.seed_hash)
        throw std::runtime_error("seed commitment");
    const auto parsed = decode_seeds(s);
    if (!parsed || encode_seeds(parsed.value) != s)
        throw std::runtime_error("seed codec");
    return parsed.value;
}
constexpr std::array<std::string_view, 8> output_names{"cases.csv", "nodes.csv",    "summaries.csv",
                                                       "trace.csv", "orders.csv",   "fills.csv",
                                                       "pairs.csv", "metadata.json"};
std::string output_manifest(const Fs& out) {
    std::string s = "RPSHOCKRESULT001\n";
    for (const auto n : output_names)
        s += file_sha256(out / n) + " " + std::to_string(std::filesystem::file_size(out / n)) +
             " " + std::string(n) + '\n';
    return s;
}
void summary(std::ostream& o, std::uint64_t id, unsigned policy, const risk_path::Summary& s) {
    o << id << ',' << policy << ',' << static_cast<unsigned>(s.status) << ',' << s.orders << ','
      << s.fills << ',' << s.rows << ',' << s.trace_truncated << ',' << s.flat_completed << ','
      << s.asof.value << ',' << s.end.value << ',' << s.flatten_from.value << ',' << s.flat_at.value
      << ',' << s.breach_time.value << ',' << s.scenario_breach_time.value << ','
      << s.unavailable_time.value << ',' << s.exposure_area.lo << ',' << s.exposure_area.hi << ','
      << s.risk_area.lo << ',' << s.risk_area.hi << ',' << s.excess_area.lo << ','
      << s.excess_area.hi << ',' << s.scenario_excess_area.lo << ',' << s.scenario_excess_area.hi
      << ',' << s.position.value << ',' << s.pending_buy.value << ',' << s.pending_sell.value << ','
      << s.turnover.value << ',' << s.cash.value << ',' << s.fees.value << ','
      << s.initial_equity.value << ',' << s.final_equity.value << ',' << s.price_pnl.value << ','
      << s.execution_cost.value << ',' << s.maximum_drawdown.value << '\n';
}
std::int64_t delta(std::int64_t a, std::int64_t b) {
    std::int64_t x{};
    if (!checked_sub(a, b, x))
        throw std::runtime_error("paired overflow");
    return x;
}
std::int64_t narrow(risk_path::Wide x) {
    if (x.hi || x.lo > INT64_MAX)
        throw std::runtime_error("paired area capacity");
    return static_cast<std::int64_t>(x.lo);
}
void outcomes(const Fs& out, const Seeds& input, const Frozen& frozen, const Identity& current,
              bool first) {
    if (current.source != frozen.id.source)
        throw std::runtime_error("runner source changed");
    if (!std::filesystem::create_directory(out))
        throw std::runtime_error("new output required");
    auto cases = csv(out / "cases.csv"), nodes = csv(out / "nodes.csv"),
         summaries = csv(out / "summaries.csv"), traces = csv(out / "trace.csv"),
         orders = csv(out / "orders.csv"), fills = csv(out / "fills.csv"),
         pairs = csv(out / "pairs.csv");
    cases << "case,seed,reference,sign,family,latency,end\n";
    nodes << "case,index,at,bid,ask,quote_sequence,quote_available,model_available,basis_sequence,"
             "basis_available,valid_until,sigma,volume,exit_cost,version,venue_volume\n";
    summaries << "case,policy,status,orders,fills,rows,truncated,flat_completed,asof,end,flatten_"
                 "from,flat_at,breach_time,scenario_breach_time,unavailable_time,exposure_lo,"
                 "exposure_hi,risk_lo,risk_hi,excess_lo,excess_hi,scenario_excess_lo,scenario_"
                 "excess_hi,position,pending_buy,pending_sell,turnover,cash,fees,initial_equity,"
                 "final_equity,price_pnl,execution_cost,mdd\n";
    traces << "case,policy,kind,at,order,position,pending_buy,pending_sell,requested,target,quota,"
              "venue_capacity,cash,fees,equity,execution_cost,price_pnl,mid,model_status,gate_"
              "status,breached,pacing_lo,pacing_hi\n";
    orders << "case,policy,id,side,quantity,sent,filled,state,reserve_price,reserve_fee\n";
    fills << "case,policy,id,order,quantity,price,fees,exchange,available\n";
    pairs << "case,policy,delta_excess_area,delta_mdd,delta_cost,delta_exposure_area,delta_risk_"
             "area,delta_breach_time,delta_unavailable_time,delta_censored,both_complete,delta_"
             "flat_time\n";
    auto work = std::make_unique<risk_path::Workspace>();
    auto trace = std::make_unique<std::array<risk_path::Row, 512>>();
    std::uint64_t id{}, total_orders{}, total_fills{}, total_rows{}, censored{}, unavailable{};
    std::array<std::uint64_t, 2> lower{}, equal{}, higher{}, worse_censor{}, worse_unavailable{};
    for (const auto seed : input)
        for (const auto q : {2, 8})
            for (const auto sign : {-1, 1})
                for (unsigned family = 0; family < 6; ++family)
                    for (const auto latency : {2ULL, 5ULL}) {
                        const Case c{++id, seed, q, sign, family, latency};
                        auto initial =
                            std::make_unique<qualification::ScheduleFixture>(q * sign, 100);
                        qualification::ShockCase setup{};
                        setup.reference = q;
                        setup.sign = sign;
                        setup.announced_volume = 1000;
                        setup.latency = latency;
                        const auto calibration = qualification::prepare_shock(*initial, setup);
                        const auto path =
                            generate(c, initial->input.observation, initial->input.inputs);
                        if (!path)
                            throw std::runtime_error("generator");
                        cases << id << ',' << seed << ',' << q << ',' << sign << ',' << family
                              << ',' << latency << ',' << path.value.end.value << '\n';
                        for (std::size_t i = 0; i < path.value.count; ++i) {
                            const auto& n = path.value.nodes[i];
                            nodes << id << ',' << i << ',' << n.at.value << ',' << n.quote.bid.value
                                  << ',' << n.quote.ask.value << ',' << n.quote.stamp.sequence
                                  << ',' << n.quote.stamp.available.value << ','
                                  << n.inputs.available.value << ',' << n.inputs.basis.sequence
                                  << ',' << n.inputs.basis.available.value << ','
                                  << n.inputs.valid_until.value << ',' << n.inputs.sigma_h.value
                                  << ',' << n.inputs.market_volume.value << ','
                                  << n.inputs.liquidation_cost.value << ',' << n.inputs.version
                                  << ',' << n.venue_volume.value << '\n';
                        }
                        std::array<risk_path::Summary, 3> results{};
                        for (unsigned p = 0; p < 3; ++p) {
                            const risk_path::Config config{calibration,
                                                           static_cast<risk_shock::Policy>(p), sign,
                                                           path.value.end, 4095};
                            const auto s = risk_path::run(
                                config, initial->input, initial->ledger,
                                {path.value.nodes.data(), path.value.count}, *work, *trace);
                            results[p] = s;
                            if (s.status != Status::ok || s.trace_truncated)
                                throw std::runtime_error("path execution");
                            summary(summaries, id, p, s);
                            for (unsigned i = 0; i < s.rows; ++i) {
                                const auto& r = (*trace)[i];
                                traces << id << ',' << p << ',' << static_cast<unsigned>(r.kind)
                                       << ',' << r.at.value << ',' << r.order << ','
                                       << r.position.value << ',' << r.pending_buy.value << ','
                                       << r.pending_sell.value << ',' << r.requested.value << ','
                                       << r.target.value << ',' << r.quota.value << ','
                                       << r.venue_capacity.value << ',' << r.cash.value << ','
                                       << r.fees.value << ',' << r.equity.value << ','
                                       << r.execution_cost.value << ',' << r.price_pnl.value << ','
                                       << r.mid.value << ','
                                       << static_cast<unsigned>(r.model_status) << ','
                                       << static_cast<unsigned>(r.gate_status) << ',' << r.breached
                                       << ',' << r.pacing_lo << ',' << r.pacing_hi << '\n';
                            }
                            work->ledger.for_each_order(
                                [&](std::uint64_t oid, const OrderRecord& o) {
                                    if (oid != 1)
                                        orders << id << ',' << p << ',' << oid << ','
                                               << static_cast<unsigned>(o.request.side) << ','
                                               << o.request.quantity.value << ','
                                               << o.request.sent.value << ',' << o.filled.value
                                               << ',' << static_cast<unsigned>(o.state) << ','
                                               << o.reserve_price.value << ','
                                               << o.reserve_fee.value << '\n';
                                });
                            for (std::uint64_t fid = 2; fid < 2 + s.fills; ++fid) {
                                const auto* f = work->ledger.fill(fid);
                                if (!f)
                                    throw std::runtime_error("missing ledger fill");
                                const auto& x = f->current;
                                fills << id << ',' << p << ',' << fid << ',' << x.order_id << ','
                                      << x.quantity.value << ',' << x.price.value << ','
                                      << x.fees.value << ',' << x.exchange.value << ','
                                      << x.available.value << '\n';
                            }
                            total_orders += s.orders;
                            total_fills += s.fills;
                            total_rows += s.rows;
                            censored += !s.flat_completed;
                            unavailable += s.unavailable_time.value > 0;
                        }
                        for (unsigned p = 1; p < 3; ++p) {
                            const auto& a = results[p];
                            const auto& b = results[0];
                            const auto primary =
                                delta(narrow(a.excess_area), narrow(b.excess_area));
                            const auto dc = int(!a.flat_completed) - int(!b.flat_completed);
                            const bool both = a.flat_completed && b.flat_completed;
                            pairs << id << ',' << p << ',' << primary << ','
                                  << delta(a.maximum_drawdown.value, b.maximum_drawdown.value)
                                  << ',' << delta(a.execution_cost.value, b.execution_cost.value)
                                  << ',' << delta(narrow(a.exposure_area), narrow(b.exposure_area))
                                  << ',' << delta(narrow(a.risk_area), narrow(b.risk_area)) << ','
                                  << delta(static_cast<std::int64_t>(a.breach_time.value),
                                           static_cast<std::int64_t>(b.breach_time.value))
                                  << ','
                                  << delta(static_cast<std::int64_t>(a.unavailable_time.value),
                                           static_cast<std::int64_t>(b.unavailable_time.value))
                                  << ',' << dc << ',' << both << ','
                                  << (both ? delta(static_cast<std::int64_t>(a.flat_at.value),
                                                   static_cast<std::int64_t>(b.flat_at.value))
                                           : 0)
                                  << '\n';
                            lower[p - 1] += primary < 0;
                            equal[p - 1] += primary == 0;
                            higher[p - 1] += primary > 0;
                            worse_censor[p - 1] += dc > 0;
                            worse_unavailable[p - 1] +=
                                a.unavailable_time.value > b.unavailable_time.value;
                        }
                    }
    sync(cases, out / "cases.csv");
    sync(nodes, out / "nodes.csv");
    sync(summaries, out / "summaries.csv");
    sync(traces, out / "trace.csv");
    sync(orders, out / "orders.csv");
    sync(fills, out / "fills.csv");
    sync(pairs, out / "pairs.csv");
    std::ostringstream m;
    m.imbue(std::locale::classic());
    m << "{\"freeze_commitment\":\"" << frozen.commitment << "\",\"source_hash\":\""
      << current.source << "\",\"producer_build\":\"" << frozen.id.build
      << "\",\"running_build\":\"" << current.build << "\",\"role\":\""
      << (frozen.role == role_text(Role::reserved_synthetic) ? "reserved_synthetic"
                                                             : "public_fixture")
      << "\",\"first_evaluation\":" << (first ? "true" : "false") << ",\"profiles\":" << id
      << ",\"runs\":" << id * 3 << ",\"orders\":" << total_orders << ",\"fills\":" << total_fills
      << ",\"trace_rows\":" << total_rows << ",\"censored_runs\":" << censored
      << ",\"unavailable_runs\":" << unavailable << ",\"primary_lower\":[" << lower[0] << ','
      << lower[1] << "],\"primary_equal\":[" << equal[0] << ',' << equal[1]
      << "],\"primary_higher\":[" << higher[0] << ',' << higher[1] << "],\"censor_deterioration\":["
      << worse_censor[0] << ',' << worse_censor[1] << "],\"unavailable_deterioration\":["
      << worse_unavailable[0] << ',' << worse_unavailable[1]
      << "],\"market_qualification\":false,\"statistical_confirmation\":false,\"native_runtime_"
         "integration\":false}\n";
    write_new(out / "metadata.json", m.str());
    write_new(out / "evaluation.manifest", output_manifest(out));
}
} // namespace
std::string file_sha256(const Fs& path) {
    provenance::Sha256 h;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("hash open");
    std::array<char, 8192> buffer{};
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (h.update({reinterpret_cast<const std::uint8_t*>(buffer.data()),
                      static_cast<std::size_t>(in.gcount())}) != Status::ok)
            throw std::runtime_error("hash capacity");
    }
    if (!in.eof())
        throw std::runtime_error("hash read");
    return provenance::hex(h.finish());
}
void prepare(const Fs& dir, const Seeds& values, Role role) {
    const auto text = encode_seeds(values);
    if (text.empty())
        throw std::runtime_error("seeds");
    const auto r = role_text(role), commitment = hash(text);
    if (!std::filesystem::create_directory(dir))
        throw std::runtime_error("new directory required");
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all);
    write_new(dir / "protocol.txt", protocol());
    write_new(dir / "role.txt", r);
    write_new(dir / "reserved.seeds", text);
    write_new(dir / "seed.commit", commitment + '\n');
    write_new(dir / "prepared.ok", prepared(r, commitment) + '\n');
}
std::string freeze(const Fs& dir, const Identity& id, std::string_view inventory) {
    if (std::filesystem::exists(dir / "opened.ok") || std::filesystem::exists(dir / "frozen.ok"))
        throw std::runtime_error("already frozen/opened");
    const auto role = read(dir / "role.txt"), seed_hash = read(dir / "seed.commit");
    if (seed_hash.size() != 65 || seed_hash.back() != '\n' ||
        (role != role_text(Role::public_fixture) && role != role_text(Role::reserved_synthetic)) ||
        read(dir / "protocol.txt") != protocol() ||
        read(dir / "prepared.ok") != prepared(role, seed_hash.substr(0, 64)) + '\n' ||
        hash(inventory) != id.source)
        throw std::runtime_error("prepare/source mismatch");
    const auto text = freeze_text(id, role, seed_hash.substr(0, 64));
    write_new(dir / "source-manifest.sha256", inventory);
    write_new(dir / "freeze.manifest", text);
    const auto h = hash(text);
    write_new(dir / "frozen.ok", h + '\n');
    return h;
}
void evaluate(const Fs& dir, std::string_view expected, const Identity& current) {
    const auto f = load(dir, expected);
    if (current.source != f.id.source || current.build != f.id.build ||
        current.executable != f.id.executable)
        throw std::runtime_error("producer binary changed");
    const auto values = seeds(dir, f);
    if (std::filesystem::exists(dir / "evaluation"))
        throw std::runtime_error("outcome directory exists");
    write_new(dir / "opened.ok", std::string(expected) + '\n');
    outcomes(dir / "evaluation", values, f, current, true);
    write_new(dir / "evaluation.ok", file_sha256(dir / "evaluation/evaluation.manifest") + '\n');
}
void replay(const Fs& dir, std::string_view expected, const Identity& current, const Fs& output) {
    const auto f = load(dir, expected);
    if (read(dir / "opened.ok") != std::string(expected) + '\n' ||
        read(dir / "evaluation.ok") != file_sha256(dir / "evaluation/evaluation.manifest") + '\n' ||
        read(dir / "evaluation/evaluation.manifest") != output_manifest(dir / "evaluation"))
        throw std::runtime_error("evaluation incomplete/tampered");
    const auto values = seeds(dir, f);
    outcomes(output, values, f, current, false);
}
} // namespace research::risk_campaign
