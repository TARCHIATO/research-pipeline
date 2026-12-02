#include "research/native_actor_journal.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
namespace research::native_actor_journal {
namespace {
using Digest = provenance::Digest;
constexpr std::size_t max_payload = 11 + batch_capacity * 73, max_header = 32768;
void put(std::span<std::byte> b, std::size_t at, std::uint64_t v, std::size_t n = 8) noexcept {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>(v >> (8 * i));
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) noexcept {
    std::uint64_t v{};
    for (std::size_t i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return v;
}
void bytes(provenance::Sha256& h, std::span<const std::byte> b) noexcept {
    (void)h.update({reinterpret_cast<const std::uint8_t*>(b.data()), b.size()});
}
Digest hash(std::span<const std::byte> b) noexcept {
    provenance::Sha256 h;
    bytes(h, b);
    return h.finish();
}
void raw(std::span<std::byte> b, std::size_t at, Digest h) noexcept {
    for (std::size_t i = 0; i < h.size(); ++i)
        b[at + i] = static_cast<std::byte>(h[i]);
}
Digest digest(std::span<const std::byte> b, std::size_t at) noexcept {
    Digest h{};
    for (std::size_t i = 0; i < h.size(); ++i)
        h[i] = std::to_integer<std::uint8_t>(b[at + i]);
    return h;
}
void word(provenance::Sha256& h, std::uint64_t v) noexcept {
    std::array<std::byte, 8> b{};
    put(b, 0, v);
    bytes(h, b);
}
void real(provenance::Sha256& h, double v) noexcept {
    word(h, std::bit_cast<std::uint64_t>(v));
}
void quote(provenance::Sha256& h, const native_scenario::Quote& q) noexcept {
    word(h, q.tick);
    word(h, static_cast<unsigned>(q.segment));
    word(h, q.event.value);
    word(h, q.available.value);
    word(h, static_cast<std::uint64_t>(q.bid));
    word(h, static_cast<std::uint64_t>(q.ask));
    word(h, q.bid_size);
    word(h, q.ask_size);
    word(h, q.executed_bid);
    word(h, q.executed_ask);
}
void funding(provenance::Sha256& h, const native_financing::State& s) noexcept {
    word(h, s.through.value);
    word(h, s.posted_through.value);
    word(h, s.next_due.value);
    for (const auto& a : {s.rounded, s.posted, s.unposted})
        for (auto m : a)
            word(h, static_cast<std::uint64_t>(m.value));
    word(h, s.postings);
    word(h, s.periods);
    word(h, s.pending);
}
void view_hash(provenance::Sha256& h, const native_actor::View& v) noexcept {
    word(h, static_cast<unsigned>(v.fault));
    word(h, v.finished);
    word(h, v.censored);
    for (auto n : {v.quotes, v.submits, v.settlements, v.filled, v.source_inputs, v.events,
                   v.risk_version, v.cancel_requests, v.declined, v.model_unavailable, v.digest})
        word(h, n);
    for (auto n :
         {v.position.value, v.pending_buy.value, v.pending_sell.value, v.cash.value, v.fees.value})
        word(h, static_cast<std::uint64_t>(n));
    word(h, v.closeout_started);
    word(h, v.liquidation_submits);
    word(h, v.liquidation_settlements);
    for (auto n : {v.closeout_entry.value, v.financing.value, v.debit_interest.value,
                   v.credit_interest.value, v.stock_borrow.value})
        word(h, static_cast<std::uint64_t>(n));
    word(h, v.cash_postings);
    funding(h, v.funding);
}
void summary_hash(provenance::Sha256& h, const native_evaluator::Summary& s) noexcept {
    word(h, static_cast<unsigned>(s.status));
    for (bool b : {s.finished, s.censored, s.hard_fault, s.return_defined, s.initial_defined,
                   s.final_defined, s.exposure_defined})
        word(h, b);
    for (auto n :
         {s.events, s.samples, s.quotes, s.rejected_events, s.observed_end.value, s.observed.value,
          s.score_observed.value, s.score_fresh.value, s.fresh.value, s.assessed.value,
          s.increase.value, s.reduce.value, s.capital_breach.value, s.risk_breach.value})
        word(h, n);
    for (auto a : {s.asset_time, s.committed_time, s.notional_time, s.score_asset_time,
                   s.score_committed_time, s.score_notional_time}) {
        word(h, a.lo);
        word(h, a.hi);
    }
    for (auto n : {s.initial_equity.value, s.final_equity.value, s.pnl.value, s.peak.value,
                   s.max_drawdown.value, s.exit_reserve.value, s.unposted_expense.value,
                   s.cash.value, s.fees.value, s.financing.value, s.position.value,
                   s.pending_buy.value, s.pending_sell.value})
        word(h, static_cast<std::uint64_t>(n));
    real(h, s.max_relative_drawdown);
    real(h, s.simple_return);
    real(h, s.average_score_inventory);
}
[[noreturn]] void io(const char* s) {
    throw JournalError(JournalFailure::io, std::string(s) + ": " + std::strerror(errno));
}
[[noreturn]] void corrupt(const char* s) {
    throw JournalError(JournalFailure::corrupt, s);
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            io("actor WAL fsync");
}
void read(int fd, std::span<std::byte> b, std::uint64_t at) {
    std::size_t done{};
    while (done < b.size()) {
        auto n = ::pread(fd, b.data() + done, b.size() - done, static_cast<off_t>(at + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("actor WAL pread");
        }
        if (n == 0)
            throw JournalError(JournalFailure::truncated, "actor WAL EOF");
        done += static_cast<std::size_t>(n);
    }
}
void write(int fd, std::span<const std::byte> b, std::uint64_t at) {
    if (at > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()) - b.size())
        io("actor WAL offset overflow");
    std::size_t done{};
    while (done < b.size()) {
        auto n = ::pwrite(fd, b.data() + done, b.size() - done, static_cast<off_t>(at + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("actor WAL pwrite");
        }
        if (n == 0)
            throw JournalError(JournalFailure::io, "actor WAL zero write");
        done += static_cast<std::size_t>(n);
    }
}
std::uint64_t size(int fd) {
    struct stat s{};
    if (::fstat(fd, &s) != 0)
        io("actor WAL fstat");
    if (!S_ISREG(s.st_mode) || s.st_size < 0)
        io("actor WAL not regular");
    return static_cast<std::uint64_t>(s.st_size);
}
std::vector<std::byte> header(native_actor::Config c, native_evaluator::Endpoint endpoint) {
    auto source = encode_source_config(native_actor::source_profile(c));
    auto finance = native_financing::encode(c.financing);
    auto eval = native_evaluator::encode(native_evaluator::configuration(c, endpoint));
    if (!source || !finance || !eval)
        throw JournalError(JournalFailure::incompatible, "actor WAL configuration");
    std::vector<std::byte> b(333 + source.value.size);
    std::size_t at{};
    const auto text = [&](std::string_view s) {
        for (char x : s)
            b[at++] = static_cast<std::byte>(x);
    };
    const auto add = [&](std::uint64_t n, std::size_t len) {
        put(b, at, n, len);
        at += len;
    };
    text("RPACT058");
    add(1, 4);
    add(b.size(), 4);
    text(source_hash);
    text(build_contract_hash);
    raw(b, at, provenance::sha256(contract));
    at += 32;
    add(static_cast<unsigned>(c.policy), 1);
    add(static_cast<std::uint64_t>(c.limit.value), 8);
    add(c.epoch.value, 8);
    add(c.liquidate, 1);
    add(static_cast<unsigned>(endpoint), 1);
    add(source.value.size, 4);
    for (auto x : source.value.view())
        b[at++] = x;
    for (auto x : finance.value.bytes)
        b[at++] = x;
    for (auto x : eval.value.bytes)
        b[at++] = x;
    if (at + 32 != b.size())
        throw std::logic_error("actor WAL header layout");
    raw(b, at, hash(std::span(b).first(at)));
    return b;
}
} // namespace
provenance::Digest final_digest(const native_actor::View& v,
                                const native_evaluator::Summary& s) noexcept {
    provenance::Sha256 h;
    word(h, UINT64_C(0x46494e414c303538));
    view_hash(h, v);
    summary_hash(h, s);
    return h.finish();
}
void Durable::record(void* p, const native_actor::Record& r) noexcept {
    auto& self = *static_cast<Durable*>(p);
    if ((!self.recovering_ || self.evidence_export_) && self.observers_.actor)
        self.observers_.actor(self.observers_.actor_context, r);
    if (!self.streaming_)
        return;
    auto& h = self.output_;
    word(h, 1);
    word(h, static_cast<unsigned>(r.kind));
    word(h, r.at.value);
    quote(h, r.quote);
    word(h, r.order);
    word(h, static_cast<unsigned>(r.side));
    for (auto n : {r.quantity.value, r.price.value, r.fee.value})
        word(h, static_cast<std::uint64_t>(n));
    view_hash(h, r.state);
    word(h, r.valid_until.value);
    const auto& c = r.cash;
    for (auto n : {c.id, c.source_id, c.reference_id, c.identity.session, c.identity.generation})
        word(h, n);
    word(h, c.identity.instrument);
    word(h, static_cast<unsigned>(c.kind));
    word(h, static_cast<std::uint64_t>(c.amount.value));
    word(h, c.period_begin.value);
    word(h, c.period_end.value);
    word(h, c.available.value);
}
void Durable::point(void* p, const native_evaluator::Sample& s,
                    const native_evaluator::Point& v) noexcept {
    auto& self = *static_cast<Durable*>(p);
    if ((!self.recovering_ || self.evidence_export_) && self.observers_.sample)
        self.observers_.sample(self.observers_.sample_context, s, v);
    if (!self.streaming_)
        return;
    auto& h = self.output_;
    word(h, 2);
    for (bool b : {s.before, s.quote_known, s.observation_accepted, s.increase, s.reduce,
                   s.capital_breached, s.risk_breached, s.hard_fault})
        word(h, b);
    for (auto n :
         {s.at.value, s.assessment_end.value, s.event_sequence, s.account_sequence, s.digest})
        word(h, n);
    word(h, static_cast<unsigned>(s.kind));
    word(h, static_cast<unsigned>(s.event_status));
    funding(h, s.funding);
    word(h, v.at.value);
    word(h, v.event_sequence);
    word(h, v.before);
    word(h, v.marked);
    word(h, v.fresh);
    word(h, static_cast<unsigned>(v.status));
    for (auto n : {v.posted_equity.value, v.unposted_expense.value, v.exit_reserve.value,
                   v.equity.value, v.peak.value, v.max_drawdown.value})
        word(h, static_cast<std::uint64_t>(n));
    real(h, v.max_relative_drawdown);
}
void Durable::notify(Phase p, std::uint32_t n) noexcept {
    if (checkpoint_ && !recovering_)
        checkpoint_(context_, p, n);
}
Durable::Durable(const std::filesystem::path& path, native_actor::Config c,
                 native_evaluator::Endpoint endpoint, bool create, TailPolicy policy,
                 Checkpoint hook, void* context, Observers observers, bool read_only,
                 void (*replay_poll)(void*), void* replay_context, ClosedInput* input,
                 bool evidence_export)
    : input_(input), observers_(observers), read_only_(read_only),
      evidence_export_(evidence_export), replay_poll_(replay_poll), replay_context_(replay_context),
      checkpoint_(hook), context_(context), recovering_(!create) {
    const auto expected = header(c, endpoint);
    try {
        if (input_ && (create || !read_only))
            throw std::invalid_argument("WAL readonly input state");
        if (!input_) {
            fd_ = ::open(path.c_str(),
                         (read_only ? O_RDONLY : O_RDWR) | O_CLOEXEC | O_NOFOLLOW |
                             (create ? O_CREAT | O_EXCL : 0),
                         0600);
            if (fd_ < 0)
                io("actor WAL open");
            if (::flock(fd_, LOCK_EX | LOCK_NB) != 0)
                throw JournalError(JournalFailure::locked, "actor WAL locked");
        }
        const auto length = input_ ? input_->size() : size(fd_);
        if (create) {
            write(fd_, expected, 0);
            sync(fd_);
            auto parent = path.parent_path();
            if (parent.empty())
                parent = ".";
            int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dir < 0)
                io("actor WAL parent");
            try {
                sync(dir);
            } catch (...) {
                ::close(dir);
                throw;
            }
            ::close(dir);
        } else {
            if (length < 16)
                throw JournalError(JournalFailure::truncated, "actor WAL header");
            std::array<std::byte, 16> prefix{};
            load(prefix, 0);
            auto n = get(prefix, 12, 4);
            if (n < 333 || n > max_header)
                corrupt("actor WAL header length");
            if (length < n)
                throw JournalError(JournalFailure::truncated, "actor WAL header");
            std::vector<std::byte> actual(static_cast<std::size_t>(n));
            load(actual, 0);
            if (hash(std::span(actual).first(actual.size() - 32)) !=
                digest(actual, actual.size() - 32))
                corrupt("actor WAL header hash");
            if (actual != expected)
                throw JournalError(JournalFailure::incompatible, "actor WAL build/config binding");
        }
        offset_ = expected.size();
        chain_ = digest(expected, expected.size() - 32);
        if (read_only_ && replay_poll_)
            replay_poll_(replay_context_);
        runner_ =
            std::make_unique<native_evaluator::Runner>(c, endpoint, point, this, record, this);
        if (evidence_export_ && observers_.ready)
            observers_.ready(observers_.ready_context, runner_->actor());
        if (!create) {
            bool pending{};
            while (offset_ < length) {
                auto left = length - offset_;
                if (left < 8)
                    break;
                std::array<std::byte, max_payload + 72> b{};
                load(std::span(b).first(8), offset_);
                auto n = get(b, 0, 4);
                if ((n ^ get(b, 4, 4)) != UINT64_C(0xffffffff) || n < 11 || n > max_payload)
                    corrupt("actor WAL frame length");
                if (left < n + 72)
                    break;
                auto f = std::span(b).first(static_cast<std::size_t>(n + 72));
                load(f, offset_);
                auto next = digest(f, f.size() - 32);
                if (digest(f, 8) != chain_ || hash(f.first(f.size() - 32)) != next)
                    corrupt("actor WAL frame chain/hash");
                if (get(f, 40) != sequence_ + 1)
                    corrupt("actor WAL command sequence");
                auto kind = std::to_integer<std::uint8_t>(f[48]);
                auto count = static_cast<std::uint16_t>(get(f, 49, 2));
                auto data = f.subspan(51, static_cast<std::size_t>(n - 11));
                if (kind == 3) {
                    if (!pending || count || data.size() != 32 || digest(data, 0) != last_output_)
                        corrupt("actor WAL result mismatch");
                    ++sequence_;
                    pending = false;
                } else {
                    if (pending || (kind != 1 && kind != 2))
                        corrupt("actor WAL command grammar");
                    if (read_only_ && replay_poll_)
                        replay_poll_(replay_context_);
                    execute(kind, count, data);
                    if (read_only_ && replay_poll_)
                        replay_poll_(replay_context_);
                    pending = true;
                }
                chain_ = next;
                offset_ += f.size();
            }
            if (offset_ != length) {
                if (read_only || policy != TailPolicy::truncate_incomplete)
                    throw JournalError(JournalFailure::truncated,
                                       "actor WAL explicit tail repair required");
                if (::ftruncate(fd_, static_cast<off_t>(offset_)) != 0)
                    io("actor WAL truncate");
                sync(fd_);
                recovery_.truncated_bytes = length - offset_;
            }
            if (read_only && (pending || !view().finished))
                corrupt("actor WAL closed verification requires committed finish");
            if (pending) {
                std::array<std::byte, 32> d{};
                raw(d, 0, last_output_);
                frame(3, 0, d);
                ++sequence_;
                recovery_.completed_uncommitted = true;
            }
        }
        if (input_)
            input_->finish();
        recovery_.commands = sequence_;
        recovery_.quotes = view().quotes;
        recovery_.verified_bytes = offset_;
        recovering_ = false;
    } catch (...) {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = -1;
        throw;
    }
}
void Durable::load(std::span<std::byte> b, std::uint64_t offset) {
    if (input_)
        input_->read(b, offset);
    else
        read(fd_, b, offset);
}
std::unique_ptr<Durable> Durable::verify_closed_input(ClosedInput& input, native_actor::Config c,
                                                      native_evaluator::Endpoint e,
                                                      void (*poll)(void*), void* context) {
    return std::unique_ptr<Durable>(new Durable({}, c, e, false, TailPolicy::reject, nullptr,
                                                nullptr, {}, true, poll, context, &input));
}
Durable::~Durable() {
    if (fd_ >= 0)
        ::close(fd_);
}
std::unique_ptr<Durable> Durable::create(const std::filesystem::path& p, native_actor::Config c,
                                         native_evaluator::Endpoint e, Checkpoint h, void* x) {
    return std::unique_ptr<Durable>(new Durable(p, c, e, true, TailPolicy::reject, h, x));
}
std::unique_ptr<Durable> Durable::open(const std::filesystem::path& p, native_actor::Config c,
                                       native_evaluator::Endpoint e, TailPolicy t, Checkpoint h,
                                       void* x) {
    return std::unique_ptr<Durable>(new Durable(p, c, e, false, t, h, x));
}
std::unique_ptr<Durable> Durable::create_observed(const std::filesystem::path& p,
                                                  native_actor::Config c,
                                                  native_evaluator::Endpoint e, Observers observers,
                                                  Checkpoint h, void* x) {
    return std::unique_ptr<Durable>(
        new Durable(p, c, e, true, TailPolicy::reject, h, x, observers));
}
std::unique_ptr<Durable> Durable::verify_closed(const std::filesystem::path& p,
                                                native_actor::Config c,
                                                native_evaluator::Endpoint e, void (*poll)(void*),
                                                void* context) {
    return std::unique_ptr<Durable>(
        new Durable(p, c, e, false, TailPolicy::reject, nullptr, nullptr, {}, true, poll, context));
}
void Durable::preflight(std::span<const native_scenario::Quote> q) const {
    if (q.empty() || q.size() > batch_capacity || view().finished || view().fault != Status::ok)
        throw JournalError(JournalFailure::incompatible, "actor WAL batch/state");
    const auto epoch =
        runner_->evaluator().config().begin.value -
        static_cast<std::uint64_t>(native_scenario::warmup) * native_scenario::cadence - 205;
    for (std::size_t n = 0; n < q.size(); ++n)
        if (!native_scenario::valid(q[n]) || q[n].tick != view().quotes + n ||
            q[n].event.value !=
                epoch + static_cast<std::uint64_t>(q[n].tick) * native_scenario::cadence)
            throw JournalError(JournalFailure::incompatible, "actor WAL noncontiguous quote");
}
void Durable::frame(std::uint8_t kind, std::uint16_t count, std::span<const std::byte> data) {
    std::array<std::byte, max_payload + 72> b{};
    auto payload = 11 + data.size();
    if (payload > max_payload)
        throw JournalError(JournalFailure::incompatible, "actor WAL payload");
    auto f = std::span(b).first(payload + 72);
    put(f, 0, payload, 4);
    put(f, 4, payload ^ UINT64_C(0xffffffff), 4);
    raw(f, 8, chain_);
    put(f, 40, sequence_ + 1);
    put(f, 48, kind, 1);
    put(f, 49, count, 2);
    std::copy(data.begin(), data.end(), f.begin() + 51);
    auto next = hash(f.first(f.size() - 32));
    raw(f, f.size() - 32, next);
    write(fd_, f, offset_);
    sync(fd_);
    offset_ += f.size();
    chain_ = next;
}
void Durable::execute(std::uint8_t kind, std::uint16_t count, std::span<const std::byte> data) {
    std::array<native_scenario::Quote, batch_capacity> quotes{};
    if (kind == 1) {
        if (!count || count > batch_capacity || data.size() != 73 * static_cast<std::size_t>(count))
            corrupt("actor WAL quote count");
        for (std::size_t n = 0; n < count; ++n) {
            auto q = native_scenario::decode(data.subspan(73 * n, 73));
            if (!q)
                corrupt("actor WAL quote codec");
            quotes[n] = q.value;
        }
        preflight(std::span(quotes).first(count));
    } else if (kind != 2 || count || !data.empty() || view().finished)
        corrupt("actor WAL finish grammar");
    output_ = provenance::Sha256{};
    word(output_, 58);
    word(output_, sequence_ + 1);
    word(output_, kind);
    word(output_, count);
    bytes(output_, data);
    streaming_ = true;
    if (kind == 1) {
        for (std::size_t n = 0; n < count; ++n) {
            if (runner_->step(quotes[n]) != Status::ok) {
                streaming_ = false;
                throw JournalError(JournalFailure::poisoned, "actor WAL execution failed");
            }
            if ((!recovering_ || evidence_export_) && observers_.step)
                observers_.step(observers_.step_context, quotes[n], runner_->actor());
            notify(Phase::step_applied, static_cast<std::uint32_t>(n + 1));
        }
    } else {
        result_ = runner_->finish();
        summary_hash(output_, result_);
    }
    view_hash(output_, view());
    last_output_ = output_.finish();
    streaming_ = false;
}
void Durable::append(std::span<const native_scenario::Quote> quotes) {
    if (busy_ || poisoned_ || read_only_)
        throw JournalError(JournalFailure::poisoned, "actor WAL busy/poisoned");
    preflight(quotes);
    std::array<std::byte, batch_capacity * 73> b{};
    std::size_t at{};
    for (const auto& q : quotes) {
        auto encoded = native_scenario::encode(q);
        std::copy(encoded.value.view().begin(), encoded.value.view().end(),
                  b.begin() + static_cast<std::ptrdiff_t>(at));
        at += 73;
    }
    busy_ = true;
    try {
        auto data = std::span(b).first(at);
        auto count = static_cast<std::uint16_t>(quotes.size());
        frame(1, count, data);
        notify(Phase::input_synced);
        execute(1, count, data);
        notify(Phase::command_applied);
        std::array<std::byte, 32> d{};
        raw(d, 0, last_output_);
        frame(3, 0, d);
        ++sequence_;
        notify(Phase::commit_synced);
        busy_ = false;
    } catch (...) {
        streaming_ = false;
        busy_ = false;
        poisoned_ = true;
        throw;
    }
}
native_evaluator::Summary Durable::finish() {
    if (busy_ || poisoned_)
        throw JournalError(JournalFailure::poisoned, "actor WAL busy/poisoned");
    if (view().finished)
        return result_;
    if (read_only_)
        throw JournalError(JournalFailure::poisoned, "actor WAL read only");
    busy_ = true;
    try {
        frame(2, 0, {});
        notify(Phase::input_synced);
        execute(2, 0, {});
        notify(Phase::command_applied);
        std::array<std::byte, 32> d{};
        raw(d, 0, last_output_);
        frame(3, 0, d);
        ++sequence_;
        notify(Phase::commit_synced);
        busy_ = false;
        return result_;
    } catch (...) {
        streaming_ = false;
        busy_ = false;
        poisoned_ = true;
        throw;
    }
}
} // namespace research::native_actor_journal
