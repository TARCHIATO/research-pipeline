#pragma once
#include "research/accounting.hpp"
#include "research/fixed_table.hpp"
#include <limits>

namespace research {
struct OrderRecord final {
    OrderRequest request{};
    Quantity filled{};
    OrderState state{OrderState::submitted};
    Time cancel_effective{}, last_fill_exchange{};
    OrderState cancel_resume_state{OrderState::submitted};
    Price reserve_price{};
    Money reserve_fee{};
};
struct Account final {
    Money cash{}, fees{};
    Quantity position{}, pending_buy{}, pending_sell{};
    std::uint64_t fill_count{};
    Money pending_buy_cash{}, pending_sell_cash{}, pending_buy_fees{}, pending_sell_fees{};
    Price buy_price_ceiling{}, sell_price_floor{};
    Money buy_fee_ceiling{}, sell_fee_ceiling{};
    Money financing{}, debit_interest{}, credit_interest{}, stock_borrow{}, financing_adjustments{};
    std::uint64_t correction_count{}, cash_posting_count{};
};
struct FillRecord final {
    Fill original{}, current{};
    std::uint64_t revision{};
};
inline void update_reserve_bounds(Account& a, Side side, std::int64_t delta, Price price,
                                  Money fee) noexcept {
    auto& p = side == Side::buy ? a.buy_price_ceiling : a.sell_price_floor;
    auto& f = side == Side::buy ? a.buy_fee_ceiling : a.sell_fee_ceiling;
    const auto qty = side == Side::buy ? a.pending_buy.value : a.pending_sell.value;
    if (qty == 0) {
        p = {};
        f = {};
        return;
    }
    if (delta > 0) {
        if (side == Side::buy) {
            if (price.value > p.value)
                p = price;
        } else if (p.value == 0 || price.value < p.value)
            p = price;
        if (fee.value > f.value)
            f = fee;
    }
}
namespace ledger_detail {
__extension__ typedef __int128 SignedWide;
inline bool narrow(SignedWide x, std::int64_t& out) noexcept {
    if (x < std::numeric_limits<std::int64_t>::min() ||
        x > std::numeric_limits<std::int64_t>::max())
        return false;
    out = static_cast<std::int64_t>(x);
    return true;
}
} // namespace ledger_detail
template <std::size_t OrderCapacity = 4096, std::size_t FillCapacity = 8192> class Ledger final {
    Identity identity_{};
    Account account_{};
    FixedTable<OrderRecord, OrderCapacity> orders_{};
    FixedTable<FillRecord, FillCapacity> fills_{};
    FixedTable<FillCorrection, FillCapacity> corrections_{};
    FixedTable<CashPosting, FillCapacity> cash_postings_{};
    FixedTable<OrderClosure, FillCapacity> closures_{};
    std::array<Time, 3> last_cash_period_{};
    [[nodiscard]] static bool working(OrderState s) noexcept {
        return s == OrderState::submitted || s == OrderState::accepted ||
               s == OrderState::cancel_pending || s == OrderState::reconciliation_required;
    }
    [[nodiscard]] static Status reservation(Account& a, const OrderRecord& o,
                                            std::int64_t delta) noexcept {
        auto& qty = o.request.side == Side::buy ? a.pending_buy : a.pending_sell;
        auto& cash = o.request.side == Side::buy ? a.pending_buy_cash : a.pending_sell_cash;
        auto& fee = o.request.side == Side::buy ? a.pending_buy_fees : a.pending_sell_fees;
        std::int64_t n{}, f{}, q{}, c{}, t{};
        if (!checked_mul(o.reserve_price.value, delta, n) ||
            !checked_mul(o.reserve_fee.value, delta, f) || !checked_add(qty.value, delta, q) ||
            !checked_add(cash.value, n, c) || !checked_add(fee.value, f, t))
            return Status::overflow;
        if (q < 0 || c < 0 || t < 0)
            return Status::invalid;
        qty.value = q;
        cash.value = c;
        fee.value = t;
        update_reserve_bounds(a, o.request.side, delta, o.reserve_price, o.reserve_fee);
        return Status::ok;
    }

  public:
    explicit Ledger(Identity id, Money cash) noexcept : identity_(id) {
        account_.cash = cash;
    }
    [[nodiscard]] const Account& account() const noexcept {
        return account_;
    }
    [[nodiscard]] const OrderRecord* order(std::uint64_t id) const noexcept {
        return orders_.find(id);
    }
    [[nodiscard]] const FillRecord* fill(std::uint64_t id) const noexcept {
        return fills_.find(id);
    }
    [[nodiscard]] const OrderClosure* closure(std::uint64_t id) const noexcept {
        return closures_.find(id);
    }
    template <class Function> void for_each_order(Function&& f) const noexcept {
        orders_.for_each(f);
    }
    [[nodiscard]] Status submit(const OrderRequest& r, Price reserve_price = {},
                                Money reserve_fee = {}) noexcept {
        if (r.id == 0 || r.decision_id == 0 || r.quantity.value <= 0 || r.identity != identity_ ||
            r.identity.session == 0 || r.identity.generation == 0 || r.identity.instrument == 0 ||
            (r.side != Side::buy && r.side != Side::sell) || reserve_price.value < 0 ||
            reserve_fee.value < 0)
            return Status::invalid;
        if (const auto* old = orders_.find(r.id))
            return old->request == r ? Status::duplicate : Status::conflict;
        if (!orders_.has_room())
            return Status::capacity;
        const OrderRecord record{
            r,          {}, OrderState::submitted, {}, {}, OrderState::submitted, reserve_price,
            reserve_fee};
        auto candidate = account_;
        const auto s = reservation(candidate, record, r.quantity.value);
        if (s != Status::ok)
            return s;
        if (!orders_.insert(r.id, record))
            return Status::capacity;
        account_ = candidate;
        return Status::ok;
    }
    [[nodiscard]] Status accept(std::uint64_t id) noexcept {
        auto* o = orders_.find(id);
        if (!o)
            return Status::unknown_order;
        if (o->state == OrderState::accepted)
            return Status::duplicate;
        if (o->state == OrderState::cancel_pending) {
            o->cancel_resume_state = OrderState::accepted;
            return Status::ok;
        }
        if (o->state == OrderState::reconciliation_required)
            return Status::ok;
        if (o->state != OrderState::submitted)
            return Status::wrong_state;
        o->state = OrderState::accepted;
        return Status::ok;
    }
    [[nodiscard]] Status request_cancel(std::uint64_t id) noexcept {
        auto* o = orders_.find(id);
        if (!o)
            return Status::unknown_order;
        if (o->state == OrderState::cancel_pending)
            return Status::duplicate;
        if (!working(o->state))
            return Status::wrong_state;
        o->cancel_resume_state = o->state;
        o->state = OrderState::cancel_pending;
        return Status::ok;
    }
    [[nodiscard]] Status cancel_reject(std::uint64_t id) noexcept {
        auto* o = orders_.find(id);
        if (!o)
            return Status::unknown_order;
        if (o->state != OrderState::cancel_pending)
            return Status::wrong_state;
        o->state = o->cancel_resume_state;
        return Status::ok;
    }
    [[nodiscard]] Status cancel_ack(std::uint64_t id, Time effective) noexcept {
        auto* o = orders_.find(id);
        if (!o)
            return Status::unknown_order;
        if (o->state == OrderState::canceled)
            return o->cancel_effective == effective ? Status::duplicate : Status::conflict;
        if (o->state != OrderState::cancel_pending || effective.value < o->request.sent.value ||
            effective.value < o->last_fill_exchange.value)
            return Status::wrong_state;
        auto candidate = account_;
        const auto s = reservation(candidate, *o, -(o->request.quantity.value - o->filled.value));
        if (s != Status::ok)
            return s;
        account_ = candidate;
        o->cancel_effective = effective;
        o->state = OrderState::canceled;
        return Status::ok;
    }
    [[nodiscard]] Status reject(std::uint64_t id) noexcept {
        auto* o = orders_.find(id);
        if (!o)
            return Status::unknown_order;
        if (o->state == OrderState::rejected)
            return Status::duplicate;
        if ((o->state != OrderState::submitted &&
             !(o->state == OrderState::cancel_pending &&
               o->cancel_resume_state == OrderState::submitted)) ||
            o->filled.value != 0)
            return Status::wrong_state;
        auto candidate = account_;
        const auto s = reservation(candidate, *o, -o->request.quantity.value);
        if (s != Status::ok)
            return s;
        account_ = candidate;
        o->state = OrderState::rejected;
        return Status::ok;
    }
    [[nodiscard]] Status apply(const Fill& f) noexcept {
        if (f.id == 0 || f.quantity.value <= 0 || f.price.value <= 0 || f.identity != identity_ ||
            f.exchange.value > f.available.value)
            return Status::invalid;
        if (const auto* old = fills_.find(f.id))
            return old->original == f ? Status::duplicate : Status::conflict;
        auto* o = orders_.find(f.order_id);
        if (!o)
            return Status::unknown_order;
        if (f.exchange.value < o->request.sent.value)
            return Status::invalid;
        if (o->state == OrderState::rejected || o->state == OrderState::filled)
            return Status::wrong_state;
        if ((o->state == OrderState::canceled || o->state == OrderState::closed) &&
            f.exchange.value > o->cancel_effective.value)
            return Status::wrong_state;
        if (f.quantity.value > o->request.quantity.value - o->filled.value)
            return Status::overfill;
        if (!fills_.has_room())
            return Status::capacity;
        const auto n = notional(f.price, f.quantity);
        if (!n)
            return n.status;
        auto candidate = account_;
        const auto signed_qty = o->request.side == Side::buy ? f.quantity.value : -f.quantity.value;
        using ledger_detail::SignedWide;
        const auto cash = static_cast<SignedWide>(candidate.cash.value) -
                          (o->request.side == Side::buy ? static_cast<SignedWide>(n.value.value)
                                                        : -static_cast<SignedWide>(n.value.value)) -
                          f.fees.value;
        if (!ledger_detail::narrow(cash, candidate.cash.value) ||
            !checked_add(candidate.position.value, signed_qty, candidate.position.value) ||
            !checked_add(candidate.fees.value, f.fees.value, candidate.fees.value) ||
            candidate.fill_count == std::numeric_limits<std::uint64_t>::max())
            return Status::overflow;
        if (working(o->state)) {
            const auto s = reservation(candidate, *o, -f.quantity.value);
            if (s != Status::ok)
                return s;
        }
        if (!fills_.insert(f.id, {f, f, 0}))
            return Status::capacity;
        ++candidate.fill_count;
        account_ = candidate;
        o->filled.value += f.quantity.value;
        if (f.exchange.value > o->last_fill_exchange.value)
            o->last_fill_exchange = f.exchange;
        if (o->filled == o->request.quantity)
            o->state = OrderState::filled;
        return Status::ok;
    }
    [[nodiscard]] Status correct(const FillCorrection& c, std::uint64_t source) noexcept {
        if (source == 0)
            return Status::unsupported;
        if (c.source_id != source || c.id == 0 || c.identity != identity_ || c.quantity.value < 0 ||
            (c.quantity.value == 0 ? (c.price.value != 0 || c.fees.value != 0)
                                   : c.price.value <= 0))
            return Status::invalid;
        if (const auto* old = corrections_.find(c.id))
            return *old == c ? Status::duplicate : Status::conflict;
        auto* f = fills_.find(c.fill_id);
        if (!f)
            return Status::unknown_order;
        if (c.expected_revision != f->revision)
            return Status::conflict;
        if (c.available.value < f->current.available.value ||
            c.available.value < f->original.exchange.value)
            return Status::invalid;
        if (!corrections_.has_room())
            return Status::capacity;
        auto* o = orders_.find(f->original.order_id);
        const auto other = o->filled.value - f->current.quantity.value;
        if (c.quantity.value > o->request.quantity.value - other)
            return Status::overfill;
        std::int64_t old_notional{}, new_notional{};
        if (!checked_mul(f->current.price.value, f->current.quantity.value, old_notional) ||
            !checked_mul(c.price.value, c.quantity.value, new_notional))
            return Status::overflow;
        const auto quantity_delta = c.quantity.value - f->current.quantity.value;
        using ledger_detail::SignedWide;
        const auto direction = o->request.side == Side::buy ? SignedWide{1} : SignedWide{-1};
        auto candidate = account_;
        if (!ledger_detail::narrow(static_cast<SignedWide>(candidate.cash.value) +
                                       direction *
                                           (static_cast<SignedWide>(old_notional) - new_notional) +
                                       f->current.fees.value - c.fees.value,
                                   candidate.cash.value) ||
            !ledger_detail::narrow(static_cast<SignedWide>(candidate.position.value) +
                                       direction * quantity_delta,
                                   candidate.position.value) ||
            !ledger_detail::narrow(static_cast<SignedWide>(candidate.fees.value) -
                                       f->current.fees.value + c.fees.value,
                                   candidate.fees.value) ||
            candidate.correction_count == std::numeric_limits<std::uint64_t>::max() ||
            f->revision == std::numeric_limits<std::uint64_t>::max())
            return Status::overflow;
        auto next_state = o->state;
        if (working(o->state)) {
            const auto s = reservation(candidate, *o, -quantity_delta);
            if (s != Status::ok)
                return s;
        } else if (o->state == OrderState::filled &&
                   other + c.quantity.value < o->request.quantity.value) {
            const auto s =
                reservation(candidate, *o, o->request.quantity.value - other - c.quantity.value);
            if (s != Status::ok)
                return s;
            next_state = OrderState::reconciliation_required;
        }
        if (other + c.quantity.value == o->request.quantity.value && working(next_state))
            next_state = OrderState::filled;
        if (!corrections_.insert(c.id, c))
            return Status::capacity;
        ++candidate.correction_count;
        account_ = candidate;
        o->filled.value = other + c.quantity.value;
        o->state = next_state;
        f->current.quantity = c.quantity;
        f->current.price = c.price;
        f->current.fees = c.fees;
        f->current.available = c.available;
        ++f->revision;
        return Status::ok;
    }
    [[nodiscard]] Status post_cash(const CashPosting& p, std::uint64_t source) noexcept {
        if (source == 0)
            return Status::unsupported;
        if (p.id == 0 || p.source_id != source || p.identity != identity_ ||
            p.kind > CashKind::financing_adjustment || p.period_begin.value >= p.period_end.value ||
            p.period_end.value > p.available.value)
            return Status::invalid;
        if (const auto* old = cash_postings_.find(p.id))
            return *old == p ? Status::duplicate : Status::conflict;
        if (!cash_postings_.has_room())
            return Status::capacity;
        const auto kind = static_cast<std::size_t>(p.kind);
        if (p.kind == CashKind::financing_adjustment) {
            const auto* old = cash_postings_.find(p.reference_id);
            if (!old || old->kind == CashKind::financing_adjustment ||
                old->period_begin != p.period_begin || old->period_end != p.period_end ||
                p.available.value < old->available.value)
                return Status::invalid;
        } else {
            if (p.amount.value < 0 || p.reference_id != 0)
                return Status::conflict;
            if (p.period_begin.value < last_cash_period_[kind].value) {
                bool overlap = false;
                cash_postings_.for_each([&](std::uint64_t, const CashPosting& old) noexcept {
                    if (old.kind == p.kind && p.period_begin.value < old.period_end.value &&
                        old.period_begin.value < p.period_end.value)
                        overlap = true;
                });
                if (overlap)
                    return Status::conflict;
            }
        }
        const auto expense = p.kind == CashKind::credit_interest ? -p.amount.value : p.amount.value;
        auto candidate = account_;
        auto& category = p.kind == CashKind::debit_interest    ? candidate.debit_interest
                         : p.kind == CashKind::credit_interest ? candidate.credit_interest
                         : p.kind == CashKind::stock_borrow    ? candidate.stock_borrow
                                                               : candidate.financing_adjustments;
        if (!checked_sub(candidate.cash.value, expense, candidate.cash.value) ||
            !checked_add(candidate.financing.value, expense, candidate.financing.value) ||
            !checked_add(category.value, p.amount.value, category.value) ||
            candidate.cash_posting_count == std::numeric_limits<std::uint64_t>::max())
            return Status::overflow;
        if (!cash_postings_.insert(p.id, p))
            return Status::capacity;
        ++candidate.cash_posting_count;
        account_ = candidate;
        if (p.kind != CashKind::financing_adjustment &&
            p.period_end.value > last_cash_period_[kind].value)
            last_cash_period_[kind] = p.period_end;
        return Status::ok;
    }
    [[nodiscard]] Status close(const OrderClosure& c, std::uint64_t source) noexcept {
        if (source == 0)
            return Status::unsupported;
        if (c.id == 0 || c.source_id != source || c.identity != identity_ ||
            c.through_exchange.value > c.available.value)
            return Status::invalid;
        if (const auto* old = closures_.find(c.id))
            return *old == c ? Status::duplicate : Status::conflict;
        auto* o = orders_.find(c.order_id);
        if (!o)
            return Status::unknown_order;
        if (c.expected_filled != o->filled ||
            c.through_exchange.value < o->last_fill_exchange.value ||
            c.through_exchange.value < o->request.sent.value)
            return Status::conflict;
        if (!closures_.has_room())
            return Status::capacity;
        auto candidate = account_;
        if (working(o->state)) {
            const auto s =
                reservation(candidate, *o, -(o->request.quantity.value - o->filled.value));
            if (s != Status::ok)
                return s;
        }
        if (!closures_.insert(c.id, c))
            return Status::capacity;
        account_ = candidate;
        o->state = OrderState::closed;
        o->cancel_effective = c.through_exchange;
        return Status::ok;
    }
    [[nodiscard]] Result<Money> liquidation_value(Price bid, Price ask,
                                                  Money exit_fees = {}) const noexcept {
        if (bid.value <= 0 || ask.value < bid.value)
            return {};
        const auto n = notional(account_.position.value >= 0 ? bid : ask, account_.position);
        if (!n)
            return {{}, n.status};
        std::int64_t out{}, net{};
        if (!checked_add(account_.cash.value, n.value.value, out) ||
            !checked_sub(out, exit_fees.value, net))
            return {{}, Status::overflow};
        return {{net}, Status::ok};
    }
};
} // namespace research
