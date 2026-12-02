#include "research/session.hpp"
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
int main() {
    try {
        using namespace research;
        PipelineConfig c{};
        c.initial_cash = {1000 * money_scale};
        c.forecast = {{1000000000}, {100}, .2, .03, .01};
        c.target = {.02, .5, {7}};
        c.risk = {{10}, {10000 * money_scale}, 1};
        c.tracking.max_child = {4};
        c.fee_per_asset = {10};
        c.order_latency = {10};
        c.capital.enabled = true;
        c.capital.max_short = {10};
        c.cost_runtime = {true,
                          901,
                          1,
                          {0},
                          {20000},
                          c.forecast.horizon,
                          {.03, .04, .02, .025, .005, .003, {10}}};
        auto core = std::make_unique<SessionEngine>(c);
        if (!core->valid_config())
            throw std::runtime_error("configuration");
        std::uint64_t seq{}, order_id{}, order_counter{}, fill_id{};
        Observation q{};
        std::cout << std::setprecision(17)
                  << "event,kind,time,quote_seq,bid,ask,bid_size,ask_size,reference,order_side,"
                     "order_quantity,fill_quantity,fill_price,fill_fee,target,policy_current,"
                     "objective,entry,adjustment,exit,borrow,projection,cost_status,commitment_"
                     "reason,cancel_buy,cancel_sell,suggested,cash,position,pending_buy,pending_"
                     "sell,fees,financing,cancel_id,generated_cancels,unresolved,digest\n";
        const auto emit = [&](Event e) {
            e.sequence = ++seq;
            auto o = core->apply(e);
            if (o.status != Status::ok || o.action_status != Status::ok || !o.consumed ||
                o.reconciliation_required)
                throw std::runtime_error("event " + std::to_string(seq));
            const auto& p = o.cost_policy;
            auto side = e.kind == EventKind::fill ? core->order(e.fill.order_id)->request.side
                                                  : e.order.side;
            std::cout << seq << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
                      << ',' << q.stamp.sequence << ',' << q.bid.value << ',' << q.ask.value << ','
                      << q.bid_size.value << ',' << q.ask_size.value << ','
                      << (e.kind == EventKind::fill     ? e.fill.order_id
                          : e.kind == EventKind::submit ? e.order.id
                                                        : e.reference)
                      << ',' << static_cast<unsigned>(side) << ',' << e.order.quantity.value << ','
                      << e.fill.quantity.value << ',' << e.fill.price.value << ','
                      << e.fill.fees.value << ',' << o.decision.target.value << ','
                      << p.policy.current.value << ',' << p.policy.objective << ','
                      << p.projected.entry << ',' << p.projected.readjustment << ','
                      << p.projected.exit << ',' << p.projected.borrow << ',' << p.projected.total
                      << ',' << static_cast<unsigned>(o.cost_status) << ','
                      << static_cast<unsigned>(o.commitment.reason) << ','
                      << o.commitment.cancel_buys << ',' << o.commitment.cancel_sells << ','
                      << o.suggested_delta.value << ',' << o.account.cash.value << ','
                      << o.account.position.value << ',' << o.account.pending_buy.value << ','
                      << o.account.pending_sell.value << ',' << o.account.fees.value << ','
                      << o.account.financing.value << ',' << o.cancel_id << ','
                      << o.generated_cancels << ',' << o.unresolved_cancels << ',' << o.digest
                      << '\n';
            return o;
        };
        for (std::uint64_t n = 0; n < 128; ++n) {
            const auto t = 1000 + n * 100;
            const bool buy = n % 2 == 0;
            q = {{{1, 1, 1}, n + 1, {t}, {t}, Quality::valid, n == 0},
                 {100 * money_scale},
                 {100 * money_scale},
                 {buy ? 160 : 40},
                 {buy ? 40 : 160}};
            Event e{};
            e.kind = EventKind::observation;
            e.available = {t};
            e.observation = q;
            (void)emit(e);
            if (order_id) {
                auto* order = core->order(order_id);
                const auto* d = core->delivery(order_id);
                const auto cancel = d->active_cancel;
                if (cancel) {
                    e = {};
                    e.kind = EventKind::cancel_transmitted;
                    e.reference = cancel;
                    e.available = {t + 1};
                    (void)emit(e);
                }
                e = {};
                e.kind = EventKind::fill;
                e.available = {t + 2};
                e.fill = {++fill_id,
                          order_id,
                          c.identity,
                          order->request.quantity,
                          {100 * money_scale},
                          {order->request.quantity.value * c.fee_per_asset.value},
                          {t - 1},
                          {t + 2}};
                (void)emit(e);
                if (cancel) {
                    e = {};
                    e.kind = EventKind::cancel_rejected;
                    e.reference = cancel;
                    e.available = {t + 3};
                    e.exchange = {t + 1};
                    (void)emit(e);
                }
            }
            auto out = core->last_outcome();
            if (n + 1 < 128 && out.suggested_delta.value != 0) {
                const auto delta = out.suggested_delta.value;
                e = {};
                e.kind = EventKind::submit;
                e.available = {t + 4};
                e.order = {order_id = ++order_counter,         out.decision.id,   c.identity,
                           delta > 0 ? Side::buy : Side::sell, {std::abs(delta)}, e.available};
                (void)emit(e);
                e = {};
                e.kind = EventKind::transmitted;
                e.reference = order_id;
                e.available = {t + 5};
                (void)emit(e);
                e = {};
                e.kind = EventKind::accepted;
                e.reference = order_id;
                e.available = {t + 6};
                e.exchange = {t + 5};
                (void)emit(e);
            } else
                order_id = 0;
        }
        Event e{};
        e.kind = EventKind::timer;
        e.available = {20001};
        (void)emit(e);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
