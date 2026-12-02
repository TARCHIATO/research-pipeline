#pragma once
#include "financing_fixture.hpp"
#include "research/native_evaluator.hpp"
namespace research::qualification {
inline native_actor::Config evaluated_config(unsigned which = 1) {
    auto c = financed_actor_config(which == 1   ? ExitCase::short_position
                                   : which == 2 ? ExitCase::blocked_bid
                                                : ExitCase::long_position);
    if (which == 0)
        c.policy = native_actor::Policy::cash;
    return c;
}
inline ExitCase evaluated_case(unsigned which) {
    return which == 1   ? ExitCase::short_position
           : which == 2 ? ExitCase::blocked_bid
                        : ExitCase::long_position;
}
} // namespace research::qualification
