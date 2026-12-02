#include "research/native_protocol.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <locale>
#include <sstream>
#include <type_traits>
namespace research::native_protocol {
namespace {
bool nonzero(const Digest& d) noexcept {
    return std::any_of(d.begin(), d.end(), [](auto x) { return x != 0; });
}
bool bound(const Binding& b) noexcept {
    return nonzero(b.source) && nonzero(b.generator) && nonzero(b.evaluator) &&
           nonzero(b.runtime) && nonzero(b.conformance);
}
bool ticket(Cohort c, std::uint32_t f, std::uint32_t n) noexcept {
    return c <= Cohort::reserved && f < 8 && n < per_family(c) && (mask(c) & (1U << f));
}
std::size_t index(Cohort c, std::uint32_t f, std::uint32_t n) noexcept {
    return static_cast<std::size_t>(c) * 128 + f * 16 + n;
}
bool open(Phase p, Cohort c) noexcept {
    return (p == Phase::training && c == Cohort::train) ||
           (p == Phase::validation && c == Cohort::validation) ||
           (p == Phase::reserved && c == Cohort::reserved);
}
bool done(const State& s, Cohort c) noexcept {
    for (std::uint32_t f = 0; f < 8; ++f)
        for (std::uint32_t n = 0; n < per_family(c); ++n)
            if (ticket(c, f, n) && s.tickets[index(c, f, n)] != 2)
                return false;
    return cases(c) != 0;
}
bool parse_digest(std::string_view s, Digest& d) noexcept {
    if (s.size() != 64)
        return false;
    auto digit = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (std::size_t n = 0; n < 32; ++n) {
        const auto a = digit(s[2 * n]), b = digit(s[2 * n + 1]);
        if (a < 0 || b < 0)
            return false;
        d[n] = static_cast<std::uint8_t>(a * 16 + b);
    }
    return true;
}
Digest root_hash(const Digest& root) noexcept {
    return provenance::sha256(
        std::string_view(reinterpret_cast<const char*>(root.data()), root.size()));
}
bool shape(const Record& r) noexcept {
    if (r.sequence == 0 || r.kind < Kind::activate || r.kind > Kind::fail_fit ||
        r.cohort > Cohort::reserved)
        return false;
    Record e{};
    e.sequence = r.sequence;
    e.kind = r.kind;
    e.cohort = r.cohort;
    switch (r.kind) {
    case Kind::activate:
        if (r.cohort != Cohort::train || !bound(r.binding))
            return false;
        e.binding = r.binding;
        break;
    case Kind::begin:
        break;
    case Kind::issue:
    case Kind::complete_case:
    case Kind::fail_case:
        if (!ticket(r.cohort, r.family, r.ordinal))
            return false;
        e.family = r.family;
        e.ordinal = r.ordinal;
        if (r.kind != Kind::issue) {
            if (!nonzero(r.artifact))
                return false;
            e.artifact = r.artifact;
        }
        break;
    case Kind::issue_fit:
    case Kind::complete_fit:
    case Kind::fail_fit:
        if (r.cohort != Cohort::train || r.ordinal >= 3 || !nonzero(r.artifact))
            return false;
        e.ordinal = r.ordinal;
        e.artifact = r.artifact;
        break;
    case Kind::finish_train:
        if (r.cohort != Cohort::train || !nonzero(r.artifact) || !nonzero(r.secondary) ||
            r.artifact == r.secondary || r.fit_count != 3 || r.trajectories != 12)
            return false;
        e.artifact = r.artifact;
        e.secondary = r.secondary;
        e.fit_count = r.fit_count;
        e.trajectories = r.trajectories;
        break;
    case Kind::select:
        if (r.cohort != Cohort::validation || !nonzero(r.artifact) || !nonzero(r.secondary) ||
            r.trajectories != 40 || r.evaluations != 520 || r.exposure_gap_ppm > 1000000)
            return false;
        if ((r.candidate == 0) != (r.baseline == 0))
            return false;
        if (r.candidate &&
            (r.candidate < 4 || r.candidate > 12 || r.baseline < 1 || r.baseline > 3))
            return false;
        e.artifact = r.artifact;
        e.secondary = r.secondary;
        e.candidate = r.candidate;
        e.baseline = r.baseline;
        e.trajectories = r.trajectories;
        e.evaluations = r.evaluations;
        e.exposure_gap_ppm = r.exposure_gap_ppm;
        break;
    case Kind::finish_reserved:
        if (r.cohort != Cohort::reserved || !nonzero(r.artifact) || !nonzero(r.secondary) ||
            r.trajectories != 128 || r.evaluations != 384)
            return false;
        e.artifact = r.artifact;
        e.secondary = r.secondary;
        e.trajectories = r.trajectories;
        e.evaluations = r.evaluations;
        break;
    }
    return e == r;
}
struct Wire {
    std::span<std::byte> out{};
    std::span<const std::byte> in{};
    std::size_t at{};
    bool reading{}, good{true};
    template <class T> void scalar(T& value) noexcept {
        if constexpr (std::is_enum_v<T>) {
            auto x = static_cast<std::underlying_type_t<T>>(value);
            scalar(x);
            value = static_cast<T>(x);
        } else {
            using U = std::make_unsigned_t<T>;
            auto x = std::bit_cast<U>(value);
            if (reading)
                x = 0;
            for (std::size_t n = 0; n < sizeof(T); ++n) {
                if (reading) {
                    if (at < in.size())
                        x |= static_cast<U>(static_cast<U>(std::to_integer<unsigned>(in[at]))
                                            << (8 * n));
                    else
                        good = false;
                } else if (at < out.size())
                    out[at] = static_cast<std::byte>((x >> (8 * n)) & 255U);
                else
                    good = false;
                ++at;
            }
            if (reading)
                value = std::bit_cast<T>(x);
        }
    }
    void digest(Digest& d) noexcept {
        for (auto& x : d)
            scalar(x);
    }
    void record(Record& r) noexcept {
        auto version = schema;
        scalar(version);
        if (version != schema)
            good = false;
        scalar(r.sequence);
        scalar(r.kind);
        scalar(r.cohort);
        scalar(r.family);
        scalar(r.ordinal);
        scalar(r.candidate);
        scalar(r.baseline);
        scalar(r.fit_count);
        scalar(r.trajectories);
        scalar(r.evaluations);
        scalar(r.exposure_gap_ppm);
        digest(r.artifact);
        digest(r.secondary);
        digest(r.binding.source);
        digest(r.binding.generator);
        digest(r.binding.evaluator);
        digest(r.binding.runtime);
        digest(r.binding.conformance);
    }
};
} // namespace
bool valid(const Design& d) noexcept {
    return d.version == schema && d.role <= Role::reserved_synthetic && nonzero(d.campaign) &&
           nonzero(d.seed_commit) && nonzero(d.creator_source);
}
std::string encode(const Design& d) {
    if (!valid(d))
        return {};
    const auto spec = specification();
    return "RPNATIVEFREEZE001\nrole " + std::to_string(static_cast<unsigned>(d.role)) +
           "\ncampaign " + provenance::hex(d.campaign) + "\nroot_commit " +
           provenance::hex(d.seed_commit) + "\ncreator " + provenance::hex(d.creator_source) +
           "\nspec " + provenance::hex(provenance::sha256(spec)) + "\n" + spec;
}
Result<Design> decode(std::string_view text) {
    if (text.size() > 32768)
        return {{}, Status::capacity};
    Design d{};
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    std::string magic, key, value;
    unsigned role{};
    std::getline(input, magic);
    if (magic != "RPNATIVEFREEZE001" || !(input >> key >> role) || key != "role" || role > 1)
        return {{}, Status::invalid};
    d.role = static_cast<Role>(role);
    for (auto name : {"campaign", "root_commit", "creator"}) {
        if (!(input >> key >> value) || key != name)
            return {{}, Status::invalid};
        auto* field = key == "campaign"      ? &d.campaign
                      : key == "root_commit" ? &d.seed_commit
                                             : &d.creator_source;
        if (!parse_digest(value, *field))
            return {{}, Status::invalid};
    }
    if (!valid(d) || encode(d) != text)
        return {{}, Status::invalid};
    return {d, Status::ok};
}
Digest commitment(const Design& d) {
    return provenance::sha256(encode(d));
}
Result<Digest> case_key(const Design& d, const Digest& root, Cohort cohort, std::uint32_t family,
                        std::uint32_t ordinal) {
    if (!valid(d) || root_hash(root) != d.seed_commit || !ticket(cohort, family, ordinal))
        return {{}, Status::invalid};
    const auto prefix = "RPNATIVECASE001\n" + provenance::hex(commitment(d)) + "\n" +
                        std::to_string(static_cast<unsigned>(cohort)) + " " +
                        std::to_string(family) + " " + std::to_string(ordinal) + "\n";
    provenance::Sha256 hash;
    const auto a =
        hash.update({reinterpret_cast<const std::uint8_t*>(prefix.data()), prefix.size()});
    const auto b = hash.update(root);
    return {hash.finish(), a == Status::ok && b == Status::ok ? Status::ok : Status::overflow};
}
Result<Digest> bootstrap_key(const Design& d, const Digest& root) {
    if (!valid(d) || root_hash(root) != d.seed_commit)
        return {{}, Status::invalid};
    const auto prefix = "RPNATIVEBOOT001\n" + provenance::hex(commitment(d)) + "\n";
    provenance::Sha256 hash;
    const auto a =
        hash.update({reinterpret_cast<const std::uint8_t*>(prefix.data()), prefix.size()});
    const auto b = hash.update(root);
    return {hash.finish(), a == Status::ok && b == Status::ok ? Status::ok : Status::overflow};
}
Result<std::uint64_t> draw(const Digest& key, std::uint64_t counter,
                           std::uint64_t modulus) noexcept {
    if (!nonzero(key) || !modulus)
        return {{}, Status::invalid};
    const auto threshold = (std::uint64_t{0} - modulus) % modulus;
    for (std::uint64_t attempt = 0; attempt < 64; ++attempt) {
        std::array<std::uint8_t, 16> suffix{};
        for (std::size_t n = 0; n < 8; ++n) {
            suffix[n] = static_cast<std::uint8_t>(counter >> (8 * n));
            suffix[n + 8] = static_cast<std::uint8_t>(attempt >> (8 * n));
        }
        provenance::Sha256 hash;
        (void)hash.update(key);
        (void)hash.update(suffix);
        const auto bytes = hash.finish();
        std::uint64_t value{};
        for (std::size_t n = 0; n < 8; ++n)
            value |= static_cast<std::uint64_t>(bytes[n]) << (8 * n);
        if (value >= threshold)
            return {value % modulus, Status::ok};
    }
    return {{}, Status::capacity};
}
bool Machine::can_issue(Cohort c, std::uint32_t f, std::uint32_t n) const noexcept {
    return ticket(c, f, n) && open(state_.phase, c) && state_.tickets[index(c, f, n)] == 0;
}
bool Machine::can_replay(Cohort c, std::uint32_t f, std::uint32_t n,
                         Digest artifact) const noexcept {
    return ticket(c, f, n) && state_.tickets[index(c, f, n)] == 2 && nonzero(artifact) &&
           state_.artifacts[index(c, f, n)] == artifact;
}
Status Machine::apply(const Record& r) noexcept {
    if (!shape(r))
        return Status::invalid;
    if (state_.sequence == UINT64_MAX)
        return Status::capacity;
    if (r.sequence != state_.sequence + 1)
        return Status::gap;
    auto next = state_;
    switch (r.kind) {
    case Kind::activate:
        if (state_.phase != Phase::frozen)
            return Status::wrong_state;
        next.binding = r.binding;
        next.phase = Phase::active;
        break;
    case Kind::begin:
        if ((r.cohort == Cohort::train && state_.phase != Phase::active) ||
            (r.cohort == Cohort::validation && state_.phase != Phase::trained) ||
            (r.cohort == Cohort::reserved && state_.phase != Phase::selected))
            return Status::wrong_state;
        next.phase = r.cohort == Cohort::train        ? Phase::training
                     : r.cohort == Cohort::validation ? Phase::validation
                                                      : Phase::reserved;
        break;
    case Kind::issue:
        if (!can_issue(r.cohort, r.family, r.ordinal))
            return Status::wrong_state;
        next.tickets[index(r.cohort, r.family, r.ordinal)] = 1;
        ++next.issued;
        break;
    case Kind::complete_case:
    case Kind::fail_case:
        if (!open(state_.phase, r.cohort) ||
            state_.tickets[index(r.cohort, r.family, r.ordinal)] != 1)
            return Status::wrong_state;
        next.artifacts[index(r.cohort, r.family, r.ordinal)] = r.artifact;
        if (r.kind == Kind::fail_case) {
            next.tickets[index(r.cohort, r.family, r.ordinal)] = 3;
            next.phase = Phase::failed;
        } else {
            next.tickets[index(r.cohort, r.family, r.ordinal)] = 2;
            ++next.completed;
        }
        break;
    case Kind::issue_fit:
        if (state_.phase != Phase::training || !done(state_, Cohort::train) ||
            state_.fit_tickets[r.ordinal] != 0)
            return Status::wrong_state;
        if (nonzero(state_.training_data) && r.artifact != state_.training_data)
            return Status::incompatible;
        next.training_data = r.artifact;
        next.fit_tickets[r.ordinal] = 1;
        break;
    case Kind::fail_fit:
        if (state_.phase != Phase::training || state_.fit_tickets[r.ordinal] != 1)
            return Status::wrong_state;
        next.fit_tickets[r.ordinal] = 3;
        next.model_artifacts[r.ordinal] = r.artifact;
        next.phase = Phase::failed;
        break;
    case Kind::complete_fit:
        if (state_.phase != Phase::training || state_.fit_tickets[r.ordinal] != 1)
            return Status::wrong_state;
        for (const auto& m : state_.model_artifacts)
            if (m == r.artifact)
                return Status::conflict;
        next.fit_tickets[r.ordinal] = 2;
        next.model_artifacts[r.ordinal] = r.artifact;
        break;
    case Kind::finish_train:
        if (state_.phase != Phase::training || !done(state_, Cohort::train))
            return Status::wrong_state;
        for (const auto fit : state_.fit_tickets)
            if (fit != 2)
                return Status::wrong_state;
        if (r.artifact != state_.training_data ||
            r.secondary != model_bundle(state_.training_data, state_.model_artifacts))
            return Status::incompatible;
        next.models = r.secondary;
        next.results = r.artifact;
        next.phase = Phase::trained;
        break;
    case Kind::select:
        if (state_.phase != Phase::validation || !done(state_, Cohort::validation))
            return Status::wrong_state;
        if (r.secondary == state_.results || r.exposure_gap_ppm > 100000)
            return Status::incompatible;
        next.selection = r.artifact;
        next.candidate = r.candidate;
        next.baseline = r.baseline;
        next.phase = r.candidate ? Phase::selected : Phase::stopped;
        break;
    case Kind::finish_reserved:
        if (state_.phase != Phase::reserved || !done(state_, Cohort::reserved))
            return Status::wrong_state;
        next.results = r.artifact;
        next.phase = Phase::complete;
        break;
    }
    next.sequence = r.sequence;
    state_ = next;
    return Status::ok;
}
Digest model_bundle(Digest data, const std::array<Digest, 3>& models) noexcept {
    provenance::Sha256 hash;
    constexpr std::string_view prefix = "RPNATIVEMODELS001\n";
    (void)hash.update({reinterpret_cast<const std::uint8_t*>(prefix.data()), prefix.size()});
    (void)hash.update(data);
    for (const auto& model : models)
        (void)hash.update(model);
    return hash.finish();
}
Result<Bytes> encode_record(const Record& record) noexcept {
    if (!shape(record))
        return {{}, Status::invalid};
    auto copy = record;
    Bytes out{};
    Wire w{out.bytes};
    w.record(copy);
    out.size = w.at;
    return {out, w.good ? Status::ok : Status::overflow};
}
Result<Record> decode_record(std::span<const std::byte> bytes) noexcept {
    Record r{};
    Wire w{{}, bytes, 0, true, true};
    w.record(r);
    return {r, w.good && w.at == bytes.size() && shape(r) ? Status::ok : Status::invalid};
}
Goal assess_goal(const GoalEvidence& e) noexcept {
    if (e.trajectories != 128 || e.replicates != 4095 || !e.sharpe_defined || !e.intervals_valid ||
        !std::isfinite(e.net_mean_lower) || !std::isfinite(e.sharpe_delta_lower) ||
        !std::isfinite(e.mdd_delta_upper) || !std::isfinite(e.mdd95_delta) ||
        !std::isfinite(e.worst_mdd_delta) || e.coverage_ppm > 1000000 ||
        e.exposure_gap_ppm > 1000000)
        return Goal::inconclusive;
    if (e.censored || e.hard_faults)
        return Goal::inconclusive;
    return e.net_mean_lower > 0 && e.sharpe_delta_lower > 0 && e.mdd_delta_upper < 0 &&
                   e.exposure_gap_ppm <= 100000 && e.coverage_ppm >= 950000 &&
                   e.mdd95_delta <= 1e-12 && e.worst_mdd_delta <= 1e-12
               ? Goal::criteria_met
               : Goal::not_demonstrated;
}
} // namespace research::native_protocol
