#pragma once
#include "research/native_actor.hpp"
#include <algorithm>
#include <cmath>
namespace research::qualification {
// PUBLIC handwritten wiring artifact. Counts and coefficients are declarations,
// not empirical fit results. No fitting or selection is performed here.
inline learning::Model learned_actor_model(bool low_support = false) {
    learning::Model m{};
    m.config.split = {{600000000}, {700000000}, {800000000}, {0}};
    m.config.labels = {{100000000}, {1000000000}, {0}, {2000000}, {1000}};
    m.config.tick = {10000};
    m.config.available = {500000000};
    m.config.minimum_rows = low_support ? 64 : 512;
    const std::uint64_t count = low_support ? 64 : 1024;
    m.normalizer = {1,           {0, 2, 0, std::log(1100.)},      {1, 1, 1, 1}, count,
                    {400000000}, m.config.split.validation_begin, Status::ok};
    m.coefficients = {.1, 0, .01, 0};
    m.intercept = 0;
    m.global = {count, .000001, -.01, 0, .01};
    m.by_sign = {{{count / 2, .000001, -.01, 0, .01}, {count / 2, .000001, -.01, 0, .01}}};
    m.status = Status::ok;
    return m;
}
inline native_actor::Config learned_actor_config(const learning::Model& m = learned_actor_model()) {
    native_actor::Config c{};
    c.policy = native_actor::Policy::learned;
    const auto text = learning::encode_model(m);
    if (text.empty() || text.size() > c.forecast.model.size())
        throw std::invalid_argument("learned actor fixture model");
    c.forecast.enabled = true;
    c.forecast.model_size = static_cast<std::uint16_t>(text.size());
    std::copy(text.begin(), text.end(), c.forecast.model.begin());
    return c;
}
} // namespace research::qualification
