#include "../scenarios/native_protocol_fixture.hpp"
#include "research/build.hpp"
#include <fstream>
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace {
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("read artifact");
    return {std::istreambuf_iterator<char>(f), {}};
}
void required(bool v, const char* m) {
    if (!v)
        throw std::runtime_error(m);
}
std::ofstream output(const std::filesystem::path& p) {
    std::ofstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    return f;
}
np::Digest parse(std::string_view text) {
    np::Digest d{};
    if (text.size() != 64)
        throw std::runtime_error("external digest length");
    for (std::size_t n = 0; n < 32; ++n) {
        auto digit = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        };
        const auto a = digit(text[2 * n]), b = digit(text[2 * n + 1]);
        if (a < 0 || b < 0)
            throw std::runtime_error("external digest syntax");
        d[n] = static_cast<std::uint8_t>(a * 16 + b);
    }
    return d;
}
void summary(std::ostream& o, const np::Frozen& f, const np::State& s) {
    o << "{\"source_hash\":\"" << source_hash << "\",\"design_commitment\":\""
      << provenance::hex(f.external) << "\",\"role\":" << unsigned(f.design.role)
      << ",\"phase\":" << unsigned(s.phase) << ",\"records\":" << s.sequence
      << ",\"issued\":" << s.issued << ",\"completed\":" << s.completed
      << ",\"candidate\":" << s.candidate << ",\"baseline\":" << s.baseline
      << ",\"market_trajectories_generated\":0,\"G2_closed\":false}\n";
}
void audit(const std::filesystem::path& dir, std::string_view inventory) {
    required(!std::filesystem::exists(dir), "new audit directory");
    std::filesystem::create_directories(dir);
    const auto f = np::freeze(dir / "public-design", np::Role::public_fixture, inventory);
    auto ledger = np::Ledger::create(dir / "public-design", f.external);
    auto records = protocol_records();
    np::Machine reference;
    auto csv = output(dir / "records.csv");
    csv << "record,kind,cohort,family,ordinal,phase,issued,completed,candidate,baseline,artifact,"
           "secondary\n";
    auto keys = output(dir / "public-keys.csv");
    keys << "cohort,family,ordinal,epoch,key,draw17,draw1000\n";
    auto binary = output(dir / "records.bin");
    for (const auto& r : records) {
        required(reference.apply(r) == Status::ok, "reference transition");
        const auto key = ledger->append(r);
        required(static_cast<bool>(key), "durable transition");
        required(ledger->state() == reference.state(), "durable state");
        const auto b = np::encode_record(r);
        required(static_cast<bool>(b), "record codec");
        binary.write(reinterpret_cast<const char*>(b.value.bytes.data()),
                     static_cast<std::streamsize>(b.value.size));
        const auto& s = ledger->state();
        csv << r.sequence << ',' << unsigned(r.kind) << ',' << unsigned(r.cohort) << ',' << r.family
            << ',' << r.ordinal << ',' << unsigned(s.phase) << ',' << s.issued << ',' << s.completed
            << ',' << s.candidate << ',' << s.baseline << ',' << provenance::hex(r.artifact) << ','
            << provenance::hex(r.secondary) << '\n';
        if (r.kind == np::Kind::issue)
            keys << unsigned(r.cohort) << ',' << r.family << ',' << r.ordinal << ','
                 << np::epoch(r.cohort, r.family, r.ordinal).value.value << ','
                 << provenance::hex(key.value) << ',' << np::draw(key.value, 0, 17).value << ','
                 << np::draw(key.value, 1, 1000).value << '\n';
    }
    csv.close();
    keys.close();
    binary.close();
    auto candidates = output(dir / "candidates.csv");
    candidates << "id,policy,limit,ridge_ppb,selectable\n";
    for (const auto& c : np::candidates())
        candidates << c.id << ',' << unsigned(c.policy) << ',' << c.limit.value << ','
                   << c.ridge_ppb << ',' << c.selectable << '\n';
    candidates.close();
    auto states = output(dir / "goals.csv");
    states << "case,trajectories,replicates,exposure,coverage,censored,faults,defined,valid,mean_"
              "lower,sharpe_lower,mdd_upper,mdd95_delta,worst_mdd_delta,goal\n";
    for (unsigned n = 0; n < 14; ++n) {
        np::GoalEvidence e{128, 4095, 10000, 990000, 0, 0, true, true, .01, .1, -.02};
        switch (n) {
        case 1:
            e.net_mean_lower = 0;
            break;
        case 2:
            e.sharpe_delta_lower = 0;
            break;
        case 3:
            e.mdd_delta_upper = 0;
            break;
        case 4:
            e.censored = 1;
            break;
        case 5:
            e.hard_faults = 1;
            break;
        case 6:
            e.sharpe_defined = false;
            break;
        case 7:
            e.trajectories = 127;
            break;
        case 8:
            e.replicates = 4094;
            break;
        case 9:
            e.exposure_gap_ppm = 100001;
            break;
        case 10:
            e.coverage_ppm = 949999;
            break;
        case 11:
            e.intervals_valid = false;
            break;
        case 12:
            e.mdd95_delta = .0001;
            break;
        case 13:
            e.worst_mdd_delta = .0001;
            break;
        default:
            break;
        }
        states << n << ',' << e.trajectories << ',' << e.replicates << ',' << e.exposure_gap_ppm
               << ',' << e.coverage_ppm << ',' << e.censored << ',' << e.hard_faults << ','
               << e.sharpe_defined << ',' << e.intervals_valid << ',' << e.net_mean_lower << ','
               << e.sharpe_delta_lower << ',' << e.mdd_delta_upper << ',' << e.mdd95_delta << ','
               << e.worst_mdd_delta << ',' << unsigned(np::assess_goal(e)) << '\n';
    }
    states.close();
    auto metadata = output(dir / "metadata.json");
    summary(metadata, f, ledger->state());
    metadata.close();
    ledger.reset();
    ledger = np::Ledger::open(dir / "public-design", f.external);
    required(ledger->state() == reference.state(), "cold state");
    auto cold = output(dir / "cold.json");
    summary(cold, f, ledger->state());
    cold.close();
    std::cout << provenance::hex(f.external) << '\n';
}
void freeze(const std::filesystem::path& dir, std::string_view inventory) {
    const auto f = np::freeze(dir, np::Role::reserved_synthetic, inventory);
    auto l = np::Ledger::create(dir, f.external);
    np::Record r{};
    r.sequence = 1;
    r.kind = np::Kind::begin;
    r.cohort = np::Cohort::train;
    required(!l->append(r), "generation forbidden before activation");
    r.kind = np::Kind::issue;
    r.family = 0;
    r.ordinal = 0;
    required(!l->append(r), "key forbidden before activation");
    r.kind = np::Kind::begin;
    r.cohort = np::Cohort::reserved;
    required(!l->append(r), "reserve forbidden before selection");
    auto metadata = output(dir / "status.json");
    summary(metadata, f, l->state());
    metadata.close();
    std::cout << provenance::hex(f.external) << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "audit") {
            audit(argv[2], read(argv[3]));
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "freeze") {
            freeze(argv[2], read(argv[3]));
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "inspect") {
            const auto expected = parse(argv[3]);
            const auto f = np::load(argv[2], expected);
            auto l = np::Ledger::open(argv[2], expected);
            summary(std::cout, f, l->state());
            return 0;
        }
        std::cerr << "audit NEW_DIR SOURCE_INVENTORY | freeze NEW_DIR SOURCE_INVENTORY | inspect "
                     "DIR EXTERNAL_COMMITMENT\n";
        return 2;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
