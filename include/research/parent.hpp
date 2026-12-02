#pragma once
#include "research/capital.hpp"
#include <algorithm>
namespace research {
struct ParentConfig final {
    std::uint64_t source{};
    Duration decision_ttl{250'000'000};
    bool round_final_lot{true};
};
struct ParentMandate final {
    std::uint64_t id{}, source{};
    Identity identity{};
    Side side{Side::buy};
    Quantity quantity{};
    Time deadline{};
    bool allow_short{};
    constexpr bool operator==(const ParentMandate&) const noexcept = default;
};
struct ParentCancel final {
    std::uint64_t parent_id{}, source{};
    Identity identity{};
    constexpr bool operator==(const ParentCancel&) const noexcept = default;
};
enum class ParentPhase : std::uint8_t {
    none,
    active,
    stopping,
    completed,
    canceled,
    expired,
    retired,
    overfilled
};
enum class ParentStop : std::uint8_t { none, requested, deadline };
struct ParentView final {
    ParentMandate mandate{};
    Time accepted{};
    Quantity executed{}, live{}, escrow{}, on_time{}, remaining{}, available{};
    ParentPhase phase{ParentPhase::none};
    ParentStop stop{ParentStop::none};
    bool deadline_met{};
    Price escrow_price{};
    Money escrow_unit_fee{};
};
// Retention is session bounded, like the trading ledger. Aggregate updates
// touch one child/parent; scanning all historical children is not a hot path.
class ParentBook final {
    struct Record final {
        ParentMandate mandate{};
        Time accepted{};
        Quantity executed{}, live{}, escrow{}, on_time{};
        ParentStop stop{ParentStop::none};
        bool retired{};
        Price escrow_price{};
        Money escrow_unit_fee{};
    };
    struct Child final {
        std::uint64_t parent{};
        Quantity filled{}, live{}, escrow{};
        bool final{};
    };
    FixedTable<Record, 256> parents_{};
    FixedTable<Child, 4096> children_{};
    std::uint64_t active_{};
    static ParentView view(const Record& r) noexcept {
        ParentView out{r.mandate, r.accepted, r.executed, r.live, r.escrow, r.on_time};
        out.stop = r.stop;
        out.escrow_price = r.escrow_price;
        out.escrow_unit_fee = r.escrow_unit_fee;
        out.remaining = {std::max<std::int64_t>(0, r.mandate.quantity.value - r.executed.value)};
        out.available = {
            std::max<std::int64_t>(0, out.remaining.value - r.live.value - r.escrow.value)};
        out.deadline_met = r.executed == r.mandate.quantity && r.on_time == r.mandate.quantity;
        if (r.executed.value > r.mandate.quantity.value)
            out.phase = ParentPhase::overfilled;
        else if (r.retired)
            out.phase = ParentPhase::retired;
        else if (r.executed == r.mandate.quantity && r.live.value == 0 && r.escrow.value == 0)
            out.phase = ParentPhase::completed;
        else if (r.stop != ParentStop::none)
            out.phase = r.live.value != 0 || r.escrow.value != 0 ? ParentPhase::stopping
                        : r.stop == ParentStop::requested        ? ParentPhase::canceled
                                                                 : ParentPhase::expired;
        else
            out.phase = ParentPhase::active;
        return out;
    }

  public:
    [[nodiscard]] std::uint64_t active_id() const noexcept {
        return active_;
    }
    [[nodiscard]] ParentView get(std::uint64_t id) const noexcept {
        const auto* r = parents_.find(id);
        return r ? view(*r) : ParentView{};
    }
    [[nodiscard]] ParentView active() const noexcept {
        return get(active_);
    }
    [[nodiscard]] Result<Account> exposure(const Account& account) const noexcept {
        const auto parent = active();
        if (parent.escrow.value == 0)
            return {account, Status::ok};
        return reserve_proposal(account, parent.mandate.side, parent.escrow, parent.escrow_price,
                                parent.escrow_unit_fee);
    }
    void tick(Time now) noexcept {
        auto* r = parents_.find(active_);
        if (r && r->stop == ParentStop::none && now.value >= r->mandate.deadline.value &&
            view(*r).phase == ParentPhase::active)
            r->stop = ParentStop::deadline;
    }
    [[nodiscard]] Status start(const ParentMandate& m, std::uint64_t source, Identity identity,
                               Time now) noexcept {
        if (source == 0 || m.source != source || m.identity != identity || m.id == 0 ||
            m.quantity.value <= 0 || m.quantity.value > max_policy_quantity ||
            (m.side != Side::buy && m.side != Side::sell))
            return Status::invalid;
        if (const auto* old = parents_.find(m.id))
            return old->mandate == m ? Status::duplicate : Status::conflict;
        if (m.deadline.value <= now.value)
            return Status::stale;
        const auto previous = active();
        if (previous.phase == ParentPhase::active || previous.phase == ParentPhase::stopping ||
            previous.live.value != 0 || previous.escrow.value != 0)
            return Status::wrong_state;
        if (!parents_.insert(m.id, {m, now}))
            return Status::capacity;
        if (auto* r = parents_.find(active_))
            r->retired = true;
        active_ = m.id;
        return Status::ok;
    }
    [[nodiscard]] Status cancel(const ParentCancel& c, std::uint64_t source,
                                Identity identity) noexcept {
        if (c.source != source || source == 0 || c.identity != identity)
            return Status::incompatible;
        auto* r = parents_.find(c.parent_id);
        if (!r)
            return Status::unknown_order;
        if (r->stop == ParentStop::requested)
            return Status::duplicate;
        if (c.parent_id != active_ || view(*r).phase != ParentPhase::active)
            return Status::wrong_state;
        r->stop = ParentStop::requested;
        return Status::ok;
    }
    [[nodiscard]] Status admissible(const OrderRequest& order) const noexcept {
        const auto r = active();
        if (order.parent_id != active_ || active_ == 0 || r.phase != ParentPhase::active ||
            order.side != r.mandate.side)
            return Status::wrong_state;
        if (order.quantity.value <= 0 || order.quantity.value > r.available.value)
            return Status::infeasible;
        if (!children_.has_room())
            return Status::capacity;
        return Status::ok;
    }
    [[nodiscard]] Status bind(const OrderRequest& order) noexcept {
        if (!children_.insert(order.id, {order.parent_id, {}, {}, {}, false}))
            return Status::capacity;
        return Status::ok;
    }
    [[nodiscard]] Status refresh(const OrderRecord& order, std::int64_t timed_delta = 0,
                                 Time exchange = {}) noexcept {
        auto* c = children_.find(order.request.id);
        if (!c)
            return Status::unknown_order;
        auto* parent = parents_.find(c->parent);
        if (!parent)
            return Status::unknown_order;
        auto next = *parent;
        auto child = *c;
        const auto remaining = order.request.quantity.value - order.filled.value;
        child.filled = order.filled;
        child.live = {};
        child.escrow = {};
        if (order.state == OrderState::submitted || order.state == OrderState::accepted ||
            order.state == OrderState::cancel_pending ||
            order.state == OrderState::reconciliation_required)
            child.live = {remaining};
        else if ((order.state == OrderState::canceled || order.state == OrderState::closed) &&
                 !child.final)
            child.escrow = {remaining};
        if (!checked_add(next.executed.value, child.filled.value - c->filled.value,
                         next.executed.value) ||
            !checked_add(next.live.value, child.live.value - c->live.value, next.live.value) ||
            !checked_add(next.escrow.value, child.escrow.value - c->escrow.value,
                         next.escrow.value))
            return Status::overflow;
        if (exchange.value <= next.mandate.deadline.value &&
            !checked_add(next.on_time.value, timed_delta, next.on_time.value))
            return Status::overflow;
        if (next.executed.value < 0 || next.live.value < 0 || next.escrow.value < 0 ||
            next.on_time.value < 0 || next.on_time.value > next.executed.value)
            return Status::invalid;
        if (next.escrow.value == 0) {
            next.escrow_price = {};
            next.escrow_unit_fee = {};
        } else if (child.escrow.value > c->escrow.value) {
            if (next.mandate.side == Side::buy)
                next.escrow_price.value =
                    std::max(next.escrow_price.value, order.reserve_price.value);
            else if (next.escrow_price.value == 0 ||
                     order.reserve_price.value < next.escrow_price.value)
                next.escrow_price = order.reserve_price;
            next.escrow_unit_fee.value =
                std::max(next.escrow_unit_fee.value, order.reserve_fee.value);
        }
        const bool historical = next.retired && child.filled != c->filled;
        *parent = next;
        *c = child;
        return historical                                          ? Status::conflict
               : next.executed.value > next.mandate.quantity.value ? Status::overfill
                                                                   : Status::ok;
    }
    [[nodiscard]] Status finalize(const OrderRecord& order) noexcept {
        auto* c = children_.find(order.request.id);
        if (!c)
            return Status::unknown_order;
        if (order.state == OrderState::canceled || order.state == OrderState::closed)
            c->final = true;
        return refresh(order);
    }
};
} // namespace research
