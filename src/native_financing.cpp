#include "research/native_financing.hpp"
#include "research/ledger.hpp"
#include <algorithm>
#include <stdexcept>
namespace research::native_financing {
bool valid(Config c) noexcept {
    if (!c.enabled)
        return c == Config{};
    return c.year.value > 0 && c.interval.value > 0 && c.interval.value <= c.year.value &&
           c.debit_ppb <= 1000000000 && c.credit_ppb <= 1000000000 && c.borrow_ppb <= 1000000000;
}
bool valid_binding(Config c, Identity id, std::uint64_t source, Time begin, Time end) noexcept {
    if (!valid(c))
        return false;
    if (!c.enabled)
        return true;
    if (!id.session || !id.generation || !id.instrument || !source || !begin.value ||
        end.value <= begin.value || end.value > static_cast<std::uint64_t>(INT64_MAX))
        return false;
    const auto duration = end.value - begin.value;
    if (duration > c.year.value)
        return false;
    const auto periods = duration / c.interval.value + (duration % c.interval.value != 0);
    return periods <= maximum_postings / 3;
}
Result<Bytes> encode(Config c) noexcept {
    if (!valid(c))
        return {{}, Status::invalid};
    Bytes b{};
    std::size_t at{};
    const auto put = [&](std::uint64_t v, unsigned n) {
        for (unsigned j = 0; j < n; ++j)
            b.bytes[at++] = static_cast<std::byte>((v >> (8 * j)) & 255U);
    };
    put(1, 4);
    put(c.enabled, 1);
    put(c.year.value, 8);
    put(c.interval.value, 8);
    put(c.debit_ppb, 4);
    put(c.credit_ppb, 4);
    put(c.borrow_ppb, 4);
    return {b, Status::ok};
}
Result<Config> decode(std::span<const std::byte> b) noexcept {
    if (b.size() != 33)
        return {{}, Status::invalid};
    std::size_t at{};
    const auto get = [&](unsigned n) {
        std::uint64_t v{};
        for (unsigned j = 0; j < n; ++j)
            v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at++])) << (8 * j);
        return v;
    };
    if (get(4) != 1)
        return {{}, Status::invalid};
    const auto enabled = get(1);
    if (enabled > 1)
        return {{}, Status::invalid};
    Config c{enabled != 0,
             {get(8)},
             {get(8)},
             static_cast<std::uint32_t>(get(4)),
             static_cast<std::uint32_t>(get(4)),
             static_cast<std::uint32_t>(get(4))};
    return {c, valid(c) ? Status::ok : Status::invalid};
}
Producer::Producer(Config c, Identity id, std::uint64_t source, Time begin, Time end)
    : config_(c), identity_(id), source_(source), begin_(begin), end_(end), through_(begin),
      posted_through_(begin),
      accrual_{CashAccrual(c.year), CashAccrual(c.year), CashAccrual(c.year)} {
    if (!valid_binding(c, id, source, begin, end))
        throw std::invalid_argument("native financing binding");
    if (!c.enabled)
        begin_ = end_ = through_ = posted_through_ = {};
}
Status Producer::advance(Time now, const Account& before, Price ask) noexcept {
    if (!config_.enabled)
        return Status::ok;
    if (now.value < begin_.value)
        return through_ == begin_ ? Status::ok : Status::future;
    if (now.value < through_.value)
        return Status::future;
    if (now.value > end_.value)
        return Status::invalid;
    if (cursor_ < 3 && now != through_)
        return Status::wrong_state;
    const Duration dt{now.value - through_.value};
    if (!dt.value)
        return Status::ok;
    if (before.cash.value == INT64_MIN || before.position.value == INT64_MIN)
        return Status::overflow;
    std::int64_t borrowed{};
    if (before.position.value < 0) {
        if (ask.value <= 0)
            return Status::unavailable;
        if (!checked_mul(-before.position.value, ask.value, borrowed))
            return Status::overflow;
    }
    const std::array<Money, 3> principal{Money{std::max<std::int64_t>(0, -before.cash.value)},
                                         Money{std::max<std::int64_t>(0, before.cash.value)},
                                         Money{borrowed}};
    const std::array<std::uint32_t, 3> rates{config_.debit_ppb, config_.credit_ppb,
                                             config_.borrow_ppb};
    auto next = accrual_;
    for (std::size_t k = 0; k < 3; ++k) {
        const auto s = next[k].add(principal[k], rates[k], dt);
        if (s != Status::ok)
            return s;
        if (!next[k].rounded_total())
            return Status::overflow;
    }
    accrual_ = next;
    through_ = now;
    return Status::ok;
}
Status Producer::prepare(Time at) noexcept {
    if (!config_.enabled)
        return Status::unsupported;
    if (cursor_ < 3)
        return Status::wrong_state;
    if (at != through_ || at.value <= posted_through_.value)
        return Status::invalid;
    if (postings_ > maximum_postings - 3)
        return Status::capacity;
    for (std::size_t k = 0; k < 3; ++k) {
        const auto total = accrual_[k].rounded_total();
        if (!total || total.value.value < paid_[k].value)
            return Status::overflow;
        batch_[k] = {postings_ + k + 1,
                     source_,
                     0,
                     identity_,
                     static_cast<CashKind>(k),
                     {total.value.value - paid_[k].value},
                     posted_through_,
                     at,
                     at};
    }
    cursor_ = 0;
    return Status::ok;
}
Result<CashPosting> Producer::next() const noexcept {
    return cursor_ < 3 ? Result<CashPosting>{batch_[cursor_], Status::ok}
                       : Result<CashPosting>{{}, Status::unavailable};
}
Status Producer::accept(const CashPosting& p) noexcept {
    if (cursor_ >= 3)
        return Status::wrong_state;
    if (p != batch_[cursor_])
        return Status::conflict;
    paid_[cursor_].value += p.amount.value;
    ++postings_;
    ++cursor_;
    if (cursor_ == 3) {
        posted_through_ = p.period_end;
        ++periods_;
    }
    return Status::ok;
}
State Producer::state() const noexcept {
    if (!config_.enabled)
        return {};
    State s{};
    s.through = through_;
    s.posted_through = posted_through_;
    s.posted = paid_;
    s.postings = postings_;
    s.periods = periods_;
    s.pending = cursor_ < 3;
    if (config_.interval.value < end_.value - posted_through_.value)
        s.next_due = {posted_through_.value + config_.interval.value};
    else if (config_.interval.value == end_.value - posted_through_.value)
        s.next_due = end_;
    for (std::size_t k = 0; k < 3; ++k) {
        s.rounded[k] = accrual_[k].rounded_total().value;
        s.unposted[k] = {s.rounded[k].value - paid_[k].value};
    }
    return s;
}
} // namespace research::native_financing
