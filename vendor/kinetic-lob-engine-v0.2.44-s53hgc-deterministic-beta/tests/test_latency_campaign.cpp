#include "kinetic/performance/LatencyCampaign.h"

#include <cassert>

int main() {
    using namespace kinetic::performance;
    LatencyCampaignConfig config{};
    config.warmup_samples = 2U;
    config.sample_capacity = 4U;
    config.budget = LatencyBudget{4U, 10U, 20U, 20U};
    LatencyCampaign<16U> campaign(1U, config);

    campaign.observe(1000U);
    campaign.observe(1000U);
    assert(!campaign.complete());
    campaign.observe(4U);
    campaign.observe(6U);
    campaign.observe(8U);
    campaign.observe(10U);
    assert(campaign.complete());
    auto accepted = campaign.result();
    assert(accepted.accepted);
    assert(accepted.warmup_samples == 2U);
    assert(accepted.measured_samples == 4U);
    assert(accepted.dropped_samples == 0U);

    campaign.observe(1U);
    const auto rejected = campaign.result();
    assert(rejected.dropped_samples == 1U);
    assert(!rejected.accepted);
    return 0;
}
