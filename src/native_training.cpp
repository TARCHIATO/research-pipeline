#include "research/native_training.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <bit>
#include <vector>
namespace research::native_training {
namespace {
constexpr std::size_t sample_bytes = 767, case_header = 184;
[[noreturn]] void bad(const char* m) {
    throw std::invalid_argument(m);
}
void require(bool ok, const char* m) {
    if (!ok)
        bad(m);
}
void put(std::string& b, std::uint64_t v, unsigned n = 8) {
    for (unsigned i = 0; i < n; ++i)
        b.push_back(static_cast<char>((v >> (8 * i)) & 255U));
}
std::uint64_t get(std::string_view b, std::size_t& at, unsigned n = 8) {
    require(at + n <= b.size(), "train063 truncated integer");
    std::uint64_t v{};
    for (unsigned i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[at++])) << (8 * i);
    return v;
}
void hash(std::string& b, Digest d) {
    b.append(reinterpret_cast<const char*>(d.data()), 32);
}
Digest hash(std::string_view b, std::size_t& at) {
    Digest d{};
    for (auto& v : d)
        v = static_cast<std::uint8_t>(get(b, at, 1));
    return d;
}
Digest parse(std::string_view b) {
    require(b.size() == 64, "train063 digest");
    Digest d{};
    for (unsigned i = 0; i < 32; ++i) {
        auto digit = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        };
        const auto a = digit(b[2 * i]), v = digit(b[2 * i + 1]);
        require(a >= 0 && v >= 0, "train063 hex");
        d[i] = static_cast<std::uint8_t>(16 * a + v);
    }
    return d;
}
void feed(provenance::Sha256& h, std::string_view b) {
    require(h.update({reinterpret_cast<const std::uint8_t*>(b.data()), b.size()}) == Status::ok,
            "train063 hash capacity");
}
provenance::Sha256 row_hash() {
    provenance::Sha256 h;
    feed(h, "RPTRAINROWS063\n");
    return h;
}
native_run::Case id(unsigned index) {
    return {native_design::Cohort::train, index / 4, index % 4, 0};
}
SourceConfig profile(Time epoch) {
    return native_actor::source_profile(native_design::actor_config(13, epoch));
}
std::string config_bytes(Time epoch) {
    const auto cfg = encode_source_config(profile(epoch));
    require(static_cast<bool>(cfg), "train063 source config");
    return {reinterpret_cast<const char*>(cfg.value.bytes.data()), cfg.value.size};
}
void validate(const Sample& s) {
    const auto& row = s.row;
    const auto& basis = s.frames[0];
    const auto& entry = s.frames[1];
    const auto& exit = s.frames[2];
    const auto& b = entry.features.quote;
    const auto& e = exit.features.quote;
    require(row.version == 1 && row.status == data::LabelStatus::mature && row.request.id > 0 &&
                row.request.id <= 8900,
            "train063 mature row");
    require(row.request.source_index == native_scenario::warmup + row.request.id - 1 &&
                row.basis_index == row.request.source_index &&
                row.entry_index == row.basis_index + 100 &&
                row.exit_index == row.basis_index + 1100,
            "train063 row indices");
    require(row.request.features == basis.features &&
                row.request.decision == basis.features.computed &&
                row.entry_due.value == row.request.decision.value + 100000000 &&
                row.exit_due.value == b.stamp.available.value + 1000000000 &&
                b.stamp.available == row.entry_due && e.stamp.available == row.exit_due &&
                row.mature_at == e.stamp.available,
            "train063 label clocks");
    require(basis.features.quote.stamp.identity == b.stamp.identity &&
                b.stamp.identity == e.stamp.identity && basis.segment == entry.segment &&
                entry.segment == exit.segment && basis.snapshot_source == entry.snapshot_source &&
                entry.snapshot_source == exit.snapshot_source &&
                basis.features.status == Status::ok,
            "train063 row segment");
    std::int64_t bid{}, ask{}, mid{}, long_net{}, short_net{};
    require(checked_sub(e.bid.value, b.bid.value, bid) &&
                checked_sub(e.ask.value, b.ask.value, ask) && checked_add(bid, ask, mid) &&
                checked_sub(e.bid.value, b.ask.value, long_net) &&
                checked_sub(long_net, 2000, long_net) &&
                checked_sub(b.bid.value, e.ask.value, short_net) &&
                checked_sub(short_net, 2000, short_net),
            "train063 label overflow");
    require(row.mid_change_twice == mid && row.long_net.value == long_net &&
                row.short_net.value == short_net &&
                data::membership(row, native_design::training_config(0).split).fold ==
                    data::Fold::train,
            "train063 label value/fold");
}
std::string encode_case(const CaseInfo& c, std::string_view records) {
    std::string b = "RPTD063\n";
    put(b, 1, 4);
    put(b, c.id.family, 4);
    put(b, c.id.ordinal, 4);
    put(b, c.epoch.value);
    put(b, c.cutoff.value);
    for (auto v : {c.quotes, c.frames, c.requests, c.samples})
        put(b, v, 4);
    put(b, c.source_config.size(), 4);
    for (auto h : {c.config, c.quote_hash, c.frame_hash, c.row_hash})
        hash(b, h);
    require(b.size() == case_header, "train063 header internal");
    b += c.source_config;
    b += records;
    hash(b, provenance::sha256(b));
    return b;
}
} // namespace
std::string encode_sample(const Sample& s) {
    validate(s);
    std::string b;
    put(b, s.row.version, 4);
    put(b, static_cast<unsigned>(s.row.status), 1);
    for (auto v :
         {s.row.request.id, s.row.request.decision.value,
          static_cast<std::uint64_t>(s.row.request.source_index),
          static_cast<std::uint64_t>(s.row.basis_index),
          static_cast<std::uint64_t>(s.row.entry_index),
          static_cast<std::uint64_t>(s.row.exit_index), s.row.entry_due.value, s.row.exit_due.value,
          s.row.mature_at.value, std::bit_cast<std::uint64_t>(s.row.mid_change_twice),
          std::bit_cast<std::uint64_t>(s.row.long_net.value),
          std::bit_cast<std::uint64_t>(s.row.short_net.value)})
        put(b, v);
    for (const auto& f : s.frames) {
        const auto bytes = native_dataset::encode(f);
        require(bytes && bytes.value.size == 222, "train063 frame codec");
        b.append(reinterpret_cast<const char*>(bytes.value.bytes.data()), bytes.value.size);
    }
    require(b.size() == sample_bytes, "train063 sample size");
    return b;
}
Sample decode_sample(std::string_view b) {
    require(b.size() == sample_bytes, "train063 sample bytes");
    Sample s{};
    std::size_t at{};
    s.row.version = static_cast<std::uint32_t>(get(b, at, 4));
    s.row.status = static_cast<data::LabelStatus>(get(b, at, 1));
    s.row.request.id = get(b, at);
    s.row.request.decision = {get(b, at)};
    s.row.request.source_index = static_cast<std::size_t>(get(b, at));
    s.row.basis_index = static_cast<std::size_t>(get(b, at));
    s.row.entry_index = static_cast<std::size_t>(get(b, at));
    s.row.exit_index = static_cast<std::size_t>(get(b, at));
    s.row.entry_due = {get(b, at)};
    s.row.exit_due = {get(b, at)};
    s.row.mature_at = {get(b, at)};
    s.row.mid_change_twice = std::bit_cast<std::int64_t>(get(b, at));
    s.row.long_net = {std::bit_cast<std::int64_t>(get(b, at))};
    s.row.short_net = {std::bit_cast<std::int64_t>(get(b, at))};
    for (auto& f : s.frames) {
        const auto d =
            native_dataset::decode({reinterpret_cast<const std::byte*>(b.data() + at), 222});
        require(static_cast<bool>(d), "train063 frame decode");
        f = d.value;
        at += 222;
    }
    s.row.request.features = s.frames[0].features;
    require(encode_sample(s) == b, "train063 canonical sample");
    return s;
}
CaseView decode_case(std::string_view b) {
    require(b.size() >= case_header + 32 && b.size() <= 16777216 && b.starts_with("RPTD063\n"),
            "train063 case envelope");
    CaseView v{};
    auto& c = v.info;
    c.id.cohort = native_design::Cohort::train;
    std::size_t at = 8;
    require(get(b, at, 4) == 1, "train063 case schema");
    c.id.family = static_cast<std::uint32_t>(get(b, at, 4));
    c.id.ordinal = static_cast<std::uint32_t>(get(b, at, 4));
    require(native_campaign::valid(c.id), "train063 case identity");
    c.epoch = {get(b, at)};
    c.cutoff = {get(b, at)};
    c.quotes = static_cast<std::uint32_t>(get(b, at, 4));
    c.frames = static_cast<std::uint32_t>(get(b, at, 4));
    c.requests = static_cast<std::uint32_t>(get(b, at, 4));
    c.samples = static_cast<std::uint32_t>(get(b, at, 4));
    const auto size = get(b, at, 4);
    c.config = hash(b, at);
    c.quote_hash = hash(b, at);
    c.frame_hash = hash(b, at);
    c.row_hash = hash(b, at);
    require(size <= 65536 && at + size + sample_bytes * 8900 + 32 == b.size() &&
                c.quotes == 80636 && c.frames == 80636 && c.requests == 10000 && c.samples == 8900,
            "train063 case counts");
    c.source_config = std::string(b.substr(at, static_cast<std::size_t>(size)));
    at += static_cast<std::size_t>(size);
    const auto epoch = native_design::epoch(c.id.cohort, c.id.family, c.id.ordinal);
    require(epoch && c.epoch == epoch.value &&
                c.cutoff.value == c.epoch.value + 75636000000ULL + 204 &&
                c.source_config == config_bytes(c.epoch) &&
                provenance::sha256(c.source_config) == c.config,
            "train063 case binding");
    v.records = b.substr(at, sample_bytes * 8900);
    require(provenance::sha256(v.records) == c.row_hash &&
                std::string_view(reinterpret_cast<const char*>(
                                     provenance::sha256(b.substr(0, b.size() - 32)).data()),
                                 32) == b.substr(b.size() - 32),
            "train063 case digest");
    return v;
}
struct Trainer::Impl final {
    struct Workspace final {
        std::vector<native_dataset::Frame> frames = std::vector<native_dataset::Frame>(80636);
        std::vector<Observation> quotes = std::vector<Observation>(80636);
        std::vector<data::QuoteMetadata> metadata = std::vector<data::QuoteMetadata>(80636);
        std::vector<data::LabelRequest> requests = std::vector<data::LabelRequest>(10000);
        std::vector<data::LabelRow> labels = std::vector<data::LabelRow>(10000);
        std::string records;
    };
    native_run::Session& session;
    std::unique_ptr<Workspace> workspace;
    std::vector<data::LabelRow> rows;
    provenance::Sha256 digest = row_hash();
    unsigned cases{};
    std::uint64_t count{};
    bool loaded{};
    explicit Impl(native_run::Session& s) : session(s) {}
    static void poll(void* p) {
        static_cast<Impl*>(p)->session.checkpoint();
    }
    void failed() noexcept {
        try {
            session.stop(provenance::sha256("native_training063_failure"));
        } catch (...) {
        }
    }
    void accept(std::string_view bytes, unsigned expected, bool materialize) {
        const auto v = decode_case(bytes);
        require(v.info.id == id(expected), "train063 completed case order");
        for (unsigned n = 0; n < 8900; ++n) {
            if (n % 256 == 0)
                session.checkpoint();
            const auto raw = v.records.substr(n * sample_bytes, sample_bytes);
            const auto sample = decode_sample(raw);
            require(sample.row.request.id == n + 1 &&
                        sample.row.mature_at.value <= v.info.cutoff.value,
                    "train063 request/cutoff");
            for (unsigned j = 0; j < 3; ++j) {
                const auto index = j == 0   ? sample.row.basis_index
                                   : j == 1 ? sample.row.entry_index
                                            : sample.row.exit_index;
                require(sample.frames[j].account_basis.available.value ==
                                v.info.epoch.value + index * 1000000 + 205 &&
                            sample.frames[j].source_sequence == index + 5,
                        "train063 frame provenance clock");
            }
            feed(digest, raw);
            if (materialize)
                rows.push_back(sample.row);
            ++count;
        }
    }
    void reload() {
        session.checkpoint();
        workspace.reset();
        rows.clear();
        rows.reserve(106800);
        count = 0;
        digest = row_hash();
        for (unsigned i = 0; i < cases; ++i) {
            const auto bytes = session.committed_train(id(i));
            accept(bytes, i, true);
        }
        loaded = true;
        session.checkpoint();
    }
};
Trainer::Trainer(native_run::Session& s) : impl_(std::make_unique<Impl>(s)) {
    const auto& state = s.state();
    require(
        !state.pending &&
            std::all_of(state.fits.begin(), state.fits.end(), [](auto f) { return f == 0; }) &&
            (state.phase == native_run::Phase::ready || state.phase == native_run::Phase::training),
        "train063 fresh/completed-prefix training only");
    if (state.phase == native_run::Phase::ready)
        s.begin_train();
    impl_->cases = s.state().completed[0];
    require(impl_->cases <= 12 && s.state().issued[0] == impl_->cases, "train063 prefix count");
    for (unsigned i = 0; i < impl_->cases; ++i) {
        const auto bytes = s.committed_train(id(i));
        impl_->accept(bytes, i, false);
    }
}
Trainer::~Trainer() = default;
CaseInfo Trainer::collect_next() {
    auto& x = *impl_;
    require(x.cases < 12 && !x.session.state().sealed, "train063 collection closed");
    const auto c = id(x.cases);
    try {
        x.session.checkpoint();
        if (!x.workspace)
            x.workspace = std::make_unique<Impl::Workspace>();
        auto& w = *x.workspace;
        w.records.clear();
        w.records.reserve(sample_bytes * 8900);
        x.session.checkpoint();
        x.session.issue(c);
        const auto epoch = native_design::epoch(c.cohort, c.family, c.ordinal).value;
        const auto cfg = profile(epoch);
        auto core = std::make_unique<SessionEngine>(cfg.account);
        auto runtime = std::make_unique<RecordedRuntime>(cfg);
        auto emitter = std::make_unique<native_scenario::Emitter>(native_scenario::PublicId{
            static_cast<native_scenario::Family>(c.family), c.ordinal, epoch});
        native_dataset::Tape tape(cfg.account.identity,
                                  {cfg.native.bridge.tick_size, cfg.account.forecast.ttl},
                                  w.frames);
        std::uint64_t source{};
        const auto append = [&](SourceInput input) {
            input.sequence = ++source;
            const auto result = runtime->apply_observed(
                input, [&]() -> const SessionEngine& { return *core; },
                [&](const Event& e) { return core->apply(e); }, tape);
            require(result.source_status == Status::ok, "train063 native source rejected");
        };
        SourceInput i{};
        i.kind = SourceKind::service;
        i.available = {epoch.value - 1000};
        i.service.kind = ServiceKind::boot;
        i.service.id = 1;
        i.service.authority = 12;
        i.service.boot = 1;
        append(i);
        i.available = {epoch.value - 900};
        i.service.kind = ServiceKind::calibration;
        i.service.id = 2;
        i.service.expected_boot = 1;
        i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
        append(i);
        append(emitter->snapshot());
        i.available = {epoch.value + 204};
        i.service.kind = ServiceKind::resume;
        i.service.id = 3;
        append(i);
        provenance::Sha256 quotes;
        for (unsigned n = 0; n < 80636; ++n) {
            const auto q = x.session.next();
            require(static_cast<bool>(q), "train063 source ended early");
            const auto encoded = native_scenario::encode(q.value);
            require(static_cast<bool>(encoded), "train063 quote codec");
            feed(quotes,
                 {reinterpret_cast<const char*>(encoded.value.bytes.data()), encoded.value.size});
            append(emitter->append(q.value));
            require(tape.frames().size() == n + 1 && tape.status() == Status::ok,
                    "train063 missing native frame");
        }
        require(!x.session.next(), "train063 extra source");
        x.session.checkpoint();
        const auto frames = tape.frames();
        for (unsigned n = 0; n < 80636; ++n)
            w.quotes[n] = frames[n].features.quote;
        for (unsigned n = 0; n < 10000; ++n) {
            const auto at = native_scenario::warmup + n;
            w.requests[n] = {static_cast<std::uint64_t>(n) + 1, frames[at].features,
                             frames[at].features.computed, at};
        }
        const Time cutoff{epoch.value + 75636000000ULL + 204};
        const auto labels =
            data::make_labels(w.quotes, w.requests, native_design::training_config(0).labels,
                              cutoff, w.metadata, w.labels);
        require(labels && labels.value == 10000, "train063 labels");
        unsigned mature{};
        for (const auto& row : w.labels) {
            if (mature % 256 == 0)
                x.session.checkpoint();
            if (row.status != data::LabelStatus::mature)
                continue;
            require(row.mature_at.value <= cutoff.value, "train063 future maturity");
            Sample sample{
                {frames[row.basis_index], frames[row.entry_index], frames[row.exit_index]}, row};
            w.records += encode_sample(sample);
            ++mature;
        }
        require(mature == 8900, "train063 unexpected mature count");
        const auto fh = native_dataset::digest(frames);
        require(static_cast<bool>(fh), "train063 frame digest");
        CaseInfo info{c,
                      epoch,
                      cutoff,
                      80636,
                      80636,
                      10000,
                      mature,
                      {},
                      quotes.finish(),
                      fh.value,
                      provenance::sha256(w.records),
                      config_bytes(epoch)};
        info.config = provenance::sha256(info.source_config);
        const auto bytes = encode_case(info, w.records);
        x.accept(bytes, x.cases, false);
        x.session.complete_train(c, bytes);
        ++x.cases;
        return info;
    } catch (...) {
        x.failed();
        throw;
    }
}
void Trainer::seal() {
    auto& x = *impl_;
    require(x.cases == 12, "train063 incomplete cohort");
    if (!x.session.state().sealed)
        x.session.seal_training();
    if (!x.loaded)
        x.reload();
}
Fitted Trainer::fit(std::uint32_t slot) {
    auto& x = *impl_;
    require(slot < 3 && x.cases == 12 && x.session.state().sealed &&
                x.session.state().fits[slot] == 0 &&
                x.session.state().phase == native_run::Phase::training,
            "train063 fit ticket precondition");
    try {
        if (!x.loaded)
            x.reload();
        require(x.rows.size() == 106800 && x.count == 106800, "train063 fit sample count");
        x.session.issue_fit(slot);
        const auto fitted = learning::fit(x.rows, native_design::training_config(slot),
                                          data::Checkpoint{&Impl::poll, &x});
        require(static_cast<bool>(fitted), "train063 actual fit failed");
        const auto bytes = learning::encode_model(fitted.value);
        FitProof p{slot,
                   x.count,
                   fitted.value.normalizer.training_until.value,
                   x.session.state().training,
                   x.digest.finish(),
                   provenance::sha256(bytes),
                   parse(source_hash),
                   parse(build_contract_hash)};
        Fitted result(p, bytes);
        x.session.complete_fit_verified(slot, result);
        return result;
    } catch (...) {
        x.failed();
        throw;
    }
}
std::uint64_t Trainer::samples() const noexcept {
    return impl_->count;
}
Digest Trainer::row_digest() const noexcept {
    return impl_->digest.finish();
}
} // namespace research::native_training
