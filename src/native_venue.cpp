#include "research/native_venue.hpp"
#include <algorithm>
#include <stdexcept>
namespace research::native_venue {
namespace {
bool same(const DispatchCommand& a, const DispatchCommand& b) noexcept {
    return a.kind == b.kind && a.attempt == b.attempt && a.reference == b.reference &&
           a.payload_hash == b.payload_hash && a.order == b.order && a.tif == b.tif &&
           a.limit == b.limit && a.maximum_fee_per_asset == b.maximum_fee_per_asset &&
           a.cancel_requested == b.cancel_requested && a.valid_until == b.valid_until;
}
} // namespace
bool valid(const Config& c) noexcept {
    return c.identity.session && c.identity.generation && c.identity.instrument &&
           c.latency.value && c.latency.value <= 86400000000000ULL && c.tick.value == 10000 &&
           c.fee_per_asset.value >= 0 && c.fee_per_asset.value <= 1000000000 &&
           c.maximum_child.value > 0 && c.maximum_child.value <= 10 && c.top_ppm <= 1000000 &&
           c.flow_ppm <= 1000000 && c.bucket_lots > 0 && c.bucket_lots <= 1000000 &&
           c.reconciliation_source;
}
Venue::Venue(Config c) : config_(c) {
    if (!valid(c))
        throw std::invalid_argument("native IOC config");
}
bool Venue::Later::operator()(const Due& a, const Due& b) const noexcept {
    return a.at.value > b.at.value || (a.at == b.at && a.ordinal > b.ordinal);
}
Result<Time> Venue::next_due() const noexcept {
    return count_ ? Result<Time>{heap_[0].at, Status::ok} : Result<Time>{{}, Status::unavailable};
}
const Settlement* Venue::result(std::uint64_t id) const noexcept {
    const auto* t = orders_.find(id);
    return t && t->complete ? &t->result : nullptr;
}
Status Venue::publish(const native_scenario::Quote& q) noexcept {
    if (!native_scenario::valid(q))
        return Status::invalid;
    if (view_.market_known) {
        if (q.tick == quote_.tick)
            return q == quote_ ? Status::duplicate : Status::conflict;
        if (q.tick != quote_.tick + 1 ||
            q.available.value != quote_.available.value + native_scenario::cadence)
            return Status::gap;
        if (q.available.value < view_.clock.value)
            return Status::stale;
        if (count_ && heap_[0].at.value < q.available.value)
            return Status::wrong_state;
    } else if (q.tick != 0)
        return Status::gap;
    auto credit = view_.credit_micro;
    if (q.segment == native_scenario::Segment::warmup)
        credit = 0;
    else
        credit = std::min(config_.bucket_lots * 1000000,
                          credit + (q.executed_bid + q.executed_ask) * config_.flow_ppm);
    quote_ = q;
    view_.market_known = true;
    view_.clock = q.available;
    view_.tick = q.tick;
    view_.buy_stock = q.ask_size * config_.top_ppm / 1000000;
    view_.sell_stock = q.bid_size * config_.top_ppm / 1000000;
    view_.credit_micro = credit;
    return Status::ok;
}
Status Venue::receive(const DispatchCommand& c, Time handoff) noexcept {
    if (const auto* old = orders_.find(c.order.id))
        return same(old->command, c) && old->handoff == handoff ? Status::duplicate
                                                                : Status::conflict;
    if (c.kind != DispatchKind::order)
        return Status::unsupported;
    if (c.tif != DispatchTif::ioc || !c.attempt || !c.reference || !c.payload_hash ||
        c.reference != c.order.id || !c.order.id || !c.order.decision_id ||
        c.order.identity != config_.identity || c.order.quantity.value <= 0 ||
        c.order.quantity.value > config_.maximum_child.value ||
        (c.order.side != Side::buy && c.order.side != Side::sell) || c.limit.value <= 0 ||
        c.maximum_fee_per_asset.value < 0 || c.cancel_requested.value)
        return Status::invalid;
    if (attempts_.find(c.attempt))
        return Status::conflict;
    if (!view_.market_known || quote_.segment == native_scenario::Segment::warmup)
        return Status::wrong_state;
    if (handoff.value < c.order.sent.value || handoff.value < view_.clock.value)
        return Status::future;
    if (handoff.value > c.valid_until.value ||
        handoff.value >= quote_.available.value + native_scenario::cadence)
        return Status::stale;
    if (count_ && heap_[0].at.value < handoff.value)
        return Status::wrong_state;
    if (handoff.value > static_cast<std::uint64_t>(INT64_MAX) - config_.latency.value)
        return Status::overflow;
    if (!orders_.has_room() || !attempts_.has_room() || count_ == capacity)
        return Status::capacity;
    const Time due{handoff.value + config_.latency.value};
    const auto ordinal = view_.admitted + 1;
    Ticket t{};
    t.command = c;
    t.handoff = handoff;
    t.due = due;
    t.ordinal = ordinal;
    // Both fixed tables were checked above; on this single-owner path insertion
    // cannot fail after validation and never allocates or evicts a prior ticket.
    if (!orders_.insert(c.order.id, t) || !attempts_.insert(c.attempt, c.order.id))
        return Status::capacity;
    heap_[count_++] = {due, ordinal, c.order.id};
    std::push_heap(heap_.begin(), heap_.begin() + static_cast<std::ptrdiff_t>(count_), Later{});
    view_.clock = handoff;
    ++view_.admitted;
    ++view_.pending;
    return Status::ok;
}
Result<Settlement> Venue::settle(Time at) noexcept {
    if (!count_)
        return {{}, Status::unavailable};
    if (at != heap_[0].at)
        return {{}, at.value < heap_[0].at.value ? Status::future : Status::stale};
    if (!view_.market_known || at.value < view_.clock.value)
        return {{}, Status::future};
    if (at.value >= quote_.available.value + native_scenario::cadence)
        return {{}, Status::stale};
    auto* t = orders_.find(heap_[0].order);
    if (!t || t->complete)
        return {{}, Status::wrong_state};
    const auto& c = t->command;
    const bool buy = c.order.side == Side::buy;
    const Price price{(buy ? quote_.ask : quote_.bid) * config_.tick.value};
    auto& stock = buy ? view_.buy_stock : view_.sell_stock;
    Settlement s{};
    s.ordinal = t->ordinal;
    s.order = c.order.id;
    s.handoff = t->handoff;
    s.arrival = at;
    s.quote_tick = quote_.tick;
    s.quote_available = quote_.available;
    s.side = c.order.side;
    s.requested = c.order.quantity;
    s.quote_price = price;
    s.stock_before = stock;
    s.credit_before = view_.credit_micro;
    std::uint64_t quantity{};
    if (config_.fee_per_asset.value > c.maximum_fee_per_asset.value)
        s.reason = Reason::fee;
    else if ((buy && price.value > c.limit.value) || (!buy && price.value < c.limit.value))
        s.reason = Reason::limit;
    else {
        quantity = std::min({static_cast<std::uint64_t>(c.order.quantity.value), stock,
                             view_.credit_micro / 1000000});
        s.reason = quantity == static_cast<std::uint64_t>(c.order.quantity.value) ? Reason::filled
                   : quantity                                                     ? Reason::partial
                   : stock == 0                                                   ? Reason::no_stock
                                                                                  : Reason::no_flow;
    }
    s.filled = {static_cast<std::int64_t>(quantity)};
    if (quantity)
        s.fill = {t->ordinal,
                  c.order.id,
                  config_.identity,
                  s.filled,
                  price,
                  {static_cast<std::int64_t>(quantity) * config_.fee_per_asset.value},
                  at,
                  at};
    s.closure = {
        t->ordinal, config_.reconciliation_source, c.order.id, config_.identity, s.filled, at, at};
    stock -= quantity;
    view_.credit_micro -= quantity * 1000000;
    s.stock_after = stock;
    s.credit_after = view_.credit_micro;
    std::pop_heap(heap_.begin(), heap_.begin() + static_cast<std::ptrdiff_t>(count_), Later{});
    --count_;
    t->result = s;
    t->complete = true;
    view_.clock = at;
    ++view_.completed;
    view_.filled_quantity += quantity;
    --view_.pending;
    return {s, Status::ok};
}
Result<Facts> facts(const Settlement& s, std::uint64_t seq) noexcept {
    if (!seq || seq > UINT64_MAX - 2 || !s.ordinal || !s.order || !s.requested.value ||
        s.filled.value < 0 || s.filled.value > s.requested.value ||
        s.arrival.value < s.handoff.value || s.closure.order_id != s.order ||
        s.closure.expected_filled != s.filled || s.closure.available != s.arrival ||
        s.closure.through_exchange != s.arrival ||
        (s.filled.value > 0 && (s.fill.order_id != s.order || s.fill.quantity != s.filled ||
                                s.fill.exchange != s.arrival || s.fill.available != s.arrival)))
        return {{}, Status::invalid};
    Facts f{};
    auto& accepted = f.events[f.size++];
    accepted.sequence = seq++;
    accepted.available = s.arrival;
    accepted.kind = EventKind::accepted;
    accepted.reference = s.order;
    accepted.exchange = s.arrival;
    if (s.filled.value) {
        auto& fill = f.events[f.size++];
        fill.sequence = seq++;
        fill.available = s.arrival;
        fill.kind = EventKind::fill;
        fill.fill = s.fill;
    }
    auto& closed = f.events[f.size++];
    closed.sequence = seq;
    closed.available = s.arrival;
    closed.kind = EventKind::order_closure;
    closed.closure = s.closure;
    for (std::size_t n = 0; n < f.size; ++n)
        if (!encode_event(f.events[n]))
            return {{}, Status::invalid};
    return {f, Status::ok};
}
} // namespace research::native_venue
