#pragma once
#include "closeout_fixture.hpp"
namespace research::qualification {
inline native_actor::Config financed_actor_config(ExitCase kind = ExitCase::short_position) {
    auto c = closeout_config(kind);
    c.policy = native_actor::Policy::tracking;
    c.forecast = {};
    c.financing = {true, native_financing::act365f, {1000000000}, 50000000, 20000000, 100000000};
    return c;
}
} // namespace research::qualification
