#include "research/native_run.hpp"
#include "research/native_archive_result.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
namespace research::native_run {
namespace {
bool nonzero(Digest d) noexcept {
    return std::any_of(d.begin(), d.end(), [](auto x) { return x != 0; });
}
void add(provenance::Sha256& h, Digest d) noexcept {
    (void)h.update(d);
}
provenance::Sha256 domain(std::string_view v) noexcept {
    provenance::Sha256 h;
    (void)h.update({reinterpret_cast<const std::uint8_t*>(v.data()), v.size()});
    return h;
}
std::uint32_t index(Case c) {
    if (!native_campaign::valid(c))
        throw std::invalid_argument("run case");
    std::uint32_t n{};
    for (unsigned i = 0; i < c.family; ++i)
        n += (native_design::mask(c.cohort) >> i) & 1U;
    n = n * native_design::per_family(c.cohort) + c.ordinal;
    return c.cohort == Cohort::train
               ? n
               : (c.cohort == Cohort::validation ? 12U : 532U) + 13 * n + c.candidate - 1;
}
unsigned ordinal(Case c) {
    unsigned n{};
    for (unsigned f = 0; f < c.family; ++f)
        n += (native_design::mask(c.cohort) >> f) & 1U;
    return n * native_design::per_family(c.cohort) + c.ordinal;
}
void put(std::string& b, std::uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 255U));
}
std::uint64_t get(std::string_view b, std::size_t& at, unsigned n) {
    if (at + n > b.size())
        throw std::invalid_argument("run codec size");
    std::uint64_t v{};
    for (unsigned i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[at++])) << (8 * i);
    return v;
}
void digest(std::string& b, Digest d) {
    b.append(reinterpret_cast<const char*>(d.data()), d.size());
}
Digest digest(std::string_view b, std::size_t& at) {
    Digest d{};
    for (auto& v : d)
        v = static_cast<std::uint8_t>(get(b, at, 1));
    return d;
}
void shape(const Event& e) {
    if (!e.sequence || e.kind < Kind::begin || e.kind > Kind::stop)
        throw std::invalid_argument("run event");
    Event x{};
    x.sequence = e.sequence;
    x.kind = e.kind;
    switch (e.kind) {
    case Kind::issue:
    case Kind::complete:
        if (!native_campaign::valid(e.id))
            throw std::invalid_argument("run event case");
        x.id = e.id;
        if (e.kind == Kind::complete) {
            x.artifact = e.artifact;
            x.bytes = e.bytes;
            if (!nonzero(x.artifact) || !x.bytes || x.bytes > 2147483648ULL)
                throw std::invalid_argument("run completed artifact");
        }
        break;
    case Kind::issue_fit:
    case Kind::complete_fit:
        if (e.slot >= 3 || !nonzero(e.artifact))
            throw std::invalid_argument("run model artifact");
        x.slot = e.slot;
        x.artifact = e.artifact;
        if (e.kind == Kind::complete_fit) {
            x.bytes = e.bytes;
            if (!x.bytes || x.bytes > 2147483648ULL)
                throw std::invalid_argument("run model size");
        }
        break;
    case Kind::select:
        if ((e.candidate != 0 &&
             (e.candidate < 4 || e.candidate > 12 || e.baseline < 1 || e.baseline > 3)) ||
            (e.candidate == 0 && e.baseline != 0))
            throw std::invalid_argument("run selection");
        x.candidate = e.candidate;
        x.baseline = e.baseline;
        [[fallthrough]];
    case Kind::seal_train:
    case Kind::validation:
    case Kind::finish:
    case Kind::stop:
        if (!nonzero(e.artifact))
            throw std::invalid_argument("run commitment");
        x.artifact = e.artifact;
        break;
    default:
        break;
    }
    if (x != e)
        throw std::invalid_argument("run noncanonical event fields");
}
} // namespace
bool valid(Limits l) noexcept {
    return l.rss > 0 && l.rss <= 536870912 && l.bytes >= 1024 && l.bytes <= 2147483648ULL &&
           l.free >= 3221225472ULL;
}
std::string encode(const Event& e) {
    shape(e);
    std::string b;
    put(b, 1, 4);
    put(b, e.sequence, 8);
    put(b, static_cast<unsigned>(e.kind), 1);
    put(b, static_cast<unsigned>(e.id.cohort), 1);
    put(b, e.id.family, 1);
    put(b, e.id.ordinal, 1);
    put(b, e.id.candidate, 1);
    put(b, e.slot, 1);
    put(b, e.candidate, 4);
    put(b, e.baseline, 4);
    digest(b, e.artifact);
    put(b, e.bytes, 8);
    return b;
}
Event decode(std::string_view b) {
    if (b.size() != 66)
        throw std::invalid_argument("run event bytes");
    std::size_t at{};
    if (get(b, at, 4) != 1)
        throw std::invalid_argument("run schema");
    Event e{};
    e.sequence = get(b, at, 8);
    e.kind = static_cast<Kind>(get(b, at, 1));
    e.id.cohort = static_cast<Cohort>(get(b, at, 1));
    e.id.family = static_cast<std::uint32_t>(get(b, at, 1));
    e.id.ordinal = static_cast<std::uint32_t>(get(b, at, 1));
    e.id.candidate = static_cast<std::uint32_t>(get(b, at, 1));
    e.slot = static_cast<std::uint32_t>(get(b, at, 1));
    e.candidate = static_cast<std::uint32_t>(get(b, at, 4));
    e.baseline = static_cast<std::uint32_t>(get(b, at, 4));
    e.artifact = digest(b, at);
    e.bytes = get(b, at, 8);
    if (encode(e) != b)
        throw std::invalid_argument("run event canonical");
    return e;
}
std::string encode_metric(Case c, const native_design::CaseMetric& m) {
    if (!native_campaign::valid(c) || c.cohort == Cohort::train || m.family != c.family ||
        m.ordinal != c.ordinal)
        throw std::invalid_argument("run metric identity");
    std::string b;
    put(b, 1, 4);
    put(b, static_cast<unsigned>(c.cohort), 1);
    put(b, c.candidate, 4);
    put(b, m.family, 4);
    put(b, m.ordinal, 4);
    for (auto d : {m.simple_return, m.mdd, m.exposure}) {
        if (!std::isfinite(d))
            throw std::invalid_argument("run finite metric");
        put(b, std::bit_cast<std::uint64_t>(d), 8);
    }
    for (auto n : {m.observed_ns, m.fresh_ns, m.scored_ns, m.covered_ns, m.capital_breach_ns,
                   m.risk_breach_ns})
        put(b, n, 8);
    for (auto f : {m.return_defined, m.censored, m.hard_fault})
        put(b, f, 1);
    return b;
}
native_design::CaseMetric decode_metric(Case c, std::string_view b) {
    if (b.size() != 92)
        throw std::invalid_argument("run metric size");
    std::size_t at{};
    if (get(b, at, 4) != 1 || get(b, at, 1) != static_cast<unsigned>(c.cohort) ||
        get(b, at, 4) != c.candidate)
        throw std::invalid_argument("run metric candidate");
    native_design::CaseMetric m{};
    m.family = static_cast<std::uint32_t>(get(b, at, 4));
    m.ordinal = static_cast<std::uint32_t>(get(b, at, 4));
    m.simple_return = std::bit_cast<double>(get(b, at, 8));
    m.mdd = std::bit_cast<double>(get(b, at, 8));
    m.exposure = std::bit_cast<double>(get(b, at, 8));
    m.observed_ns = get(b, at, 8);
    m.fresh_ns = get(b, at, 8);
    m.scored_ns = get(b, at, 8);
    m.covered_ns = get(b, at, 8);
    m.capital_breach_ns = get(b, at, 8);
    m.risk_breach_ns = get(b, at, 8);
    m.return_defined = get(b, at, 1) != 0;
    m.censored = get(b, at, 1) != 0;
    m.hard_fault = get(b, at, 1) != 0;
    if (encode_metric(c, m) != b)
        throw std::invalid_argument("run metric canonical");
    return m;
}
Digest Machine::training_bundle() const noexcept {
    auto h = domain("RPNATIVETRAINDATA062\n");
    for (unsigned i = 0; i < 12; ++i)
        add(h, artifacts_[i]);
    return h.finish();
}
Digest Machine::committed_artifact(Case c) const {
    const auto i = index(c);
    if (state_.tickets[i] != 2)
        throw std::invalid_argument("run uncommitted case");
    return artifacts_[i];
}
Digest Machine::committed_model(std::uint32_t slot) const {
    if (slot >= 3 || state_.fits[slot] != 2)
        throw std::invalid_argument("run uncommitted model");
    return models_[slot];
}
Digest Machine::model_bundle() const noexcept {
    auto h = domain("RPNATIVEMODELS062\n");
    add(h, state_.training);
    for (auto d : models_)
        add(h, d);
    return h.finish();
}
Digest Machine::selection_digest() const noexcept {
    auto h = domain("RPNATIVESELECTION062\n");
    auto s = selection();
    std::array<std::uint8_t, 8> b{};
    for (unsigned i = 0; i < 4; ++i) {
        b[i] = static_cast<std::uint8_t>(s.candidate >> (8 * i));
        b[i + 4] = static_cast<std::uint8_t>(s.baseline >> (8 * i));
    }
    (void)h.update(b);
    add(h, state_.training);
    add(h, state_.models);
    for (unsigned i = 12; i < 532; ++i)
        add(h, artifacts_[i]);
    return h.finish();
}
Digest Machine::result_digest() const noexcept {
    auto h = domain("RPNATIVERESULTS062\n");
    add(h, state_.selection);
    for (unsigned f = 0; f < 8; ++f)
        for (unsigned n = 0; n < 16; ++n)
            for (auto id : {state_.candidate, state_.baseline, 13U}) {
                if (id == 0)
                    return {};
                add(h, artifacts_[532 + 13 * (f * 16 + n) + id - 1]);
            }
    return h.finish();
}
Status Machine::apply(const Event& e, std::string_view payload) {
    try {
        shape(e);
    } catch (const std::invalid_argument&) {
        return Status::invalid;
    }
    auto copy = *this;
    const auto result = copy.step(e, payload);
    if (result == Status::ok)
        *this = copy;
    return result;
}
Status Machine::step(const Event& e, std::string_view payload) {
    if (e.sequence != state_.sequence + 1 || e.sequence > 2000)
        return Status::gap;
    if (state_.phase == Phase::stopped || state_.phase == Phase::failed ||
        state_.phase == Phase::awaiting_inference)
        return Status::wrong_state;
    const bool attached = e.kind == Kind::complete || e.kind == Kind::complete_fit;
    if (attached ? (payload.size() != e.bytes || provenance::sha256(payload) != e.artifact)
                 : !payload.empty())
        return Status::incompatible;
    if (e.kind == Kind::stop) {
        state_.phase = Phase::failed;
        if (state_.pending == 1)
            state_.tickets[index(state_.pending_case)] = 3;
        if (state_.pending == 2)
            state_.fits[state_.slot] = 3;
        state_.pending = 0;
        state_.sequence = e.sequence;
        return Status::ok;
    }
    if (state_.pending && e.kind != Kind::complete && e.kind != Kind::complete_fit)
        return Status::wrong_state;
    switch (e.kind) {
    case Kind::begin:
        if (state_.phase != Phase::ready)
            return Status::wrong_state;
        state_.phase = Phase::training;
        break;
    case Kind::issue: {
        if (state_.pending || !native_campaign::valid(e.id))
            return Status::wrong_state;
        const auto c = static_cast<unsigned>(e.id.cohort);
        if ((c == 0 && (state_.phase != Phase::training || state_.sealed)) ||
            (c == 1 && state_.phase != Phase::validation) ||
            (c == 2 && state_.phase != Phase::reserved))
            return Status::wrong_state;
        if (c == 2 && e.id.candidate != state_.candidate && e.id.candidate != state_.baseline &&
            e.id.candidate != 13)
            return Status::invalid;
        const auto i = index(e.id);
        constexpr std::array<unsigned, 3> budgets{12, 520, 384};
        if (state_.tickets[i] || state_.issued[c] >= budgets[c])
            return Status::conflict;
        state_.tickets[i] = 1;
        ++state_.issued[c];
        state_.pending = 1;
        state_.pending_case = e.id;
        break;
    }
    case Kind::complete: {
        if (state_.pending != 1 || e.id != state_.pending_case)
            return Status::wrong_state;
        const auto i = index(e.id);
        if (e.id.cohort != Cohort::train) {
            native_design::CaseMetric m{};
            try {
                if (payload.starts_with("RPEX064\n") ||
                    (payload.starts_with("RPWX065\n") || payload.starts_with("RPWZ066\n"))) {
                    const auto v =
                        payload.starts_with("RPWZ066\n")
                            ? native_execution::decode_archive_result(payload).durable.result
                        : payload.starts_with("RPWX065\n")
                            ? native_execution::decode_wal_result(payload).result
                            : native_execution::decode_result(payload);
                    if (v.proof.id != e.id || v.proof.dataset != state_.training ||
                        v.proof.models != state_.models)
                        return Status::incompatible;
                    m = native_execution::metric(v);
                } else
                    m = decode_metric(e.id, payload);
            } catch (const std::invalid_argument&) {
                return Status::invalid;
            }
            if (e.id.cohort == Cohort::validation)
                grid_[e.id.candidate - 1][ordinal(e.id)] = m;
        }
        artifacts_[i] = e.artifact;
        state_.tickets[i] = 2;
        ++state_.completed[static_cast<unsigned>(e.id.cohort)];
        state_.pending = 0;
        break;
    }
    case Kind::seal_train:
        if (state_.phase != Phase::training || state_.sealed || state_.completed[0] != 12 ||
            e.artifact != training_bundle())
            return Status::wrong_state;
        state_.training = e.artifact;
        state_.sealed = true;
        break;
    case Kind::issue_fit:
        if (state_.phase != Phase::training || !state_.sealed || state_.fits[e.slot] ||
            e.artifact != state_.training)
            return Status::wrong_state;
        state_.fits[e.slot] = 1;
        state_.pending = 2;
        state_.slot = e.slot;
        break;
    case Kind::complete_fit:
        if (state_.pending != 2 || e.slot != state_.slot)
            return Status::wrong_state;
        for (auto d : models_)
            if (d == e.artifact)
                return Status::conflict;
        models_[e.slot] = e.artifact;
        state_.fits[e.slot] = 2;
        state_.pending = 0;
        break;
    case Kind::validation:
        if (state_.phase != Phase::training || !state_.sealed ||
            !std::all_of(state_.fits.begin(), state_.fits.end(), [](auto f) { return f == 2; }) ||
            e.artifact != model_bundle())
            return Status::wrong_state;
        state_.models = e.artifact;
        state_.phase = Phase::validation;
        break;
    case Kind::select: {
        if (state_.phase != Phase::validation || state_.completed[1] != 520)
            return Status::wrong_state;
        const auto s = selection();
        if (e.candidate != s.candidate || e.baseline != s.baseline ||
            e.artifact != selection_digest())
            return Status::incompatible;
        state_.candidate = s.candidate;
        state_.baseline = s.baseline;
        state_.selection = e.artifact;
        state_.phase = s.candidate ? Phase::selected : Phase::stopped;
        break;
    }
    case Kind::reserved:
        if (state_.phase != Phase::selected)
            return Status::wrong_state;
        state_.phase = Phase::reserved;
        break;
    case Kind::finish:
        if (state_.phase != Phase::reserved || state_.completed[2] != 384 ||
            e.artifact != result_digest())
            return Status::wrong_state;
        state_.results = e.artifact;
        state_.phase = Phase::awaiting_inference;
        break;
    default:
        return Status::invalid;
    }
    state_.sequence = e.sequence;
    return Status::ok;
}
} // namespace research::native_run
