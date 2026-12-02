#pragma once
#include "learned_actor_fixture.hpp"
namespace research::qualification {
enum class ExitCase : unsigned { long_position, short_position, blocked_bid };
inline native_actor::Config closeout_config(ExitCase kind = ExitCase::long_position) {
    auto c = learned_actor_config();
    c.limit = {8};
    c.liquidate = true;
    if (kind == ExitCase::short_position) {
        c.policy = native_actor::Policy::tracking;
        c.forecast = {};
    }
    return c;
}
// Handwritten observable-depth boundary fixtures. Price/clock innovations are
// public050; no latent signal or future fill is passed to Actor.
class CloseoutQuotes {
    native_scenario::Generator generator_{{native_scenario::Family::persistent, 0, {1000000000}}};
    ExitCase kind_;

  public:
    explicit CloseoutQuotes(ExitCase kind = ExitCase::long_position) : kind_(kind) {}
    native_scenario::Quote next() {
        auto q = generator_.next().value;
        if (q.segment != native_scenario::Segment::warmup) {
            const bool short_position = kind_ == ExitCase::short_position;
            q.bid_size = short_position ? 100 : 1000;
            q.ask_size = short_position ? 1000 : 100;
            if (kind_ == ExitCase::blocked_bid &&
                q.segment == native_scenario::Segment::liquidation) {
                q.bid_size = 1;
                q.ask_size = 1099;
                q.executed_bid = 0;
                q.executed_ask = 10;
            }
        }
        return q;
    }
};
} // namespace research::qualification
