#pragma once
#include "research/cost_policy.hpp"
#include "research/parent.hpp"
namespace research {
// A remaining-obligation projection, never an alpha target or a ledger posting.
struct ParentCostState final {
    Status status{Status::unsupported};
    std::uint64_t source{}, version{}, parent_id{};
    Time evaluated{}, valid_until{};
    Duration horizon{};
    Quantity executed{}, live{}, escrow{}, remaining{}, available{}, current{}, terminal{};
    ResolvedCosts costs{};
    CostProjection projected{};
};
[[nodiscard]] ParentCostState project_parent_costs(const ParentView&, const Account&,
                                                   const Observation&, Time,
                                                   const CostRuntimeConfig&) noexcept;
} // namespace research
