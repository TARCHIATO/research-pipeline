#include "kinetic/performance/LatencyCampaignRunner.h"

#include <cassert>

int main() {
    using namespace kinetic::performance;
    LatencyCampaignConfig config{};
    config.warmup_samples = 2U;
    config.sample_capacity = 8U;
    config.budget = LatencyBudget{8U, 10U, 20U, 20U};
    LatencyCampaignRunner<3U, 256U> runner(1U, config);

    const auto accepted = runner.run(3U, [](const std::size_t run,
                                            const std::uint64_t sample) {
        (void)run;
        (void)sample;
        return 5U;
    });
    assert(accepted.accepted);
    assert(accepted.executed_runs == 3U);
    assert(accepted.accepted_runs == 3U);
    assert(accepted.worst_p99_ns == 5U);

    const auto rejected = runner.run(3U, [](const std::size_t run,
                                            const std::uint64_t sample) {
        return (run == 1U && sample >= 2U) ? 100U : 5U;
    });
    assert(!rejected.accepted);
    assert(rejected.accepted_runs == 2U);
    assert(rejected.worst_p99_ns == 100U);

    const auto truncated = runner.run(4U, [](const std::size_t run,
                                             const std::uint64_t sample) {
        (void)run;
        (void)sample;
        return 5U;
    });
    assert(truncated.truncated);
    assert(!truncated.accepted);
    return 0;
}
