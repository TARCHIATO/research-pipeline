#pragma once
#include "producer_fixture.hpp"
namespace research::qualification {
inline PipelineConfig history_config(bool rolling = true, bool pacing = false) {
    auto c = risk_config();
    if (rolling)
        c.risk_control.history = RiskHistoryPolicy::rolling_window;
    if (pacing)
        c.risk_control.pacing = {true, {1}};
    return c;
}
// Rebuild a fresh test runtime from its two initial recorded inputs under the
// chosen immutable configuration. No live engine configuration is changed.
inline std::unique_ptr<ProducerFixture> history_producer(bool pacing = false) {
    auto f = std::make_unique<ProducerFixture>();
    auto initial = std::move(f->inputs);
    f->config.account.risk_control.history = RiskHistoryPolicy::rolling_window;
    if (pacing)
        f->config.account.risk_control.pacing = {true, {1}};
    f->runtime = std::make_unique<RecordedRuntime>(f->config);
    f->engine = std::make_unique<SessionEngine>(f->config.account);
    f->inputs.clear();
    f->events.clear();
    f->digests.clear();
    for (const auto& input : initial)
        (void)f->append(input);
    return f;
}
} // namespace research::qualification
