#pragma once
#include "schedule_fixture.hpp"
namespace research::qualification {
inline PipelineConfig state_config(bool paced = true) {
    auto c = schedule_config(paced);
    c.risk_control.budget.input_ttl = {20};
    return c;
}
inline EventOutcome state_quote(RiskDriver& d, int sign, bool first = false) {
    Event e{};
    e.kind = EventKind::observation;
    d.quote = {{{1, 1, 1}, ++d.quotes, {d.time + 1}, {d.time + 1}, Quality::valid, true},
               {99999990},
               {100000010},
               {sign < 0 ? 1000 : 3000},
               {sign < 0 ? 3000 : 1000}};
    e.observation = d.quote;
    return d.emit(e, first ? Status::unavailable : Status::ok);
}
inline void state_seed(RiskDriver& d, std::int64_t q, bool pending) {
    const auto sign = q < 0 ? -1 : 1;
    state_quote(d, sign, true);
    d.update();
    for (std::int64_t n = 0; n < std::abs(q); ++n) {
        d.submit(static_cast<std::uint64_t>(n + 1), sign);
        schedule_fill(d, static_cast<std::uint64_t>(n + 1), static_cast<std::uint64_t>(n + 1), {1},
                      sign > 0 ? Side::buy : Side::sell, {d.time + 2});
    }
    if (pending) {
        if (std::abs(q) == 2)
            state_quote(d, -sign);
        d.submit(3, std::abs(q) == 2 ? -sign : sign);
    }
}
inline EventOutcome state_update(RiskDriver& d, std::int64_t sigma, std::int64_t volume,
                                 Status expected = Status::ok) {
    Event e{};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(d.config, d.quote, d.core().last_outcome().risk_version,
                                     {d.time + 1}, {volume});
    e.risk_update.inputs.sigma_h = {sigma};
    return d.emit(e, expected);
}
inline constexpr unsigned state_profile_count = 540;
template <class F> void for_each_state(F&& f) {
    unsigned id{};
    for (auto q : {-2, -1, 0, 1, 2})
        for (bool paced : {false, true})
            for (auto sigma : {500000, 1000000, 4000000})
                for (auto volume : {0, 10, 1000})
                    for (bool pending : {false, true})
                        for (auto offset : {0ULL, 10ULL, 21ULL})
                            f(++id, q, paced, sigma, volume, pending, offset);
}
} // namespace research::qualification
