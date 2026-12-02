#pragma once
#include "research/contracts.hpp"
namespace research {
// A domain is an adapter/boot identity, never a guess from timestamp magnitude.
struct ClockReading final {
    std::uint64_t source_domain{}, local_domain{};
    Time source{}, received{}, checked{};
};
struct ClockCalibration final {
    std::uint64_t source_domain{}, local_domain{}, revision{};
    std::int64_t offset_ns{}; // local = source + offset +/- uncertainty
    Duration uncertainty{};
    Time valid_from{}, valid_until{}; // in the local domain
    bool synchronized{};
};
struct ClockPolicy final {
    Duration maximum_availability_age{}, maximum_source_delay{}, maximum_uncertainty{};
    bool require_source_delay{};
};
struct ClockAssessment final {
    Status status{Status::unavailable};
    Duration availability_age{}, source_delay_lower{}, source_delay_upper{};
    bool source_delay_known{};
};
[[nodiscard]] ClockAssessment assess_clocks(const ClockReading&, const ClockCalibration&,
                                            const ClockPolicy&) noexcept;
// Translate elapsed monotonic time into the journal's declared logical domain.
// No wall clock or persisted raw steady_clock epoch is used. A reset poisons it.
class MonotonicTimeline final {
    Time raw_origin_{}, logical_origin_{}, raw_last_{};
    Status status_{Status::ok};

  public:
    MonotonicTimeline(Time raw, Time logical) noexcept
        : raw_origin_(raw), logical_origin_(logical), raw_last_(raw) {}
    [[nodiscard]] Result<Time> sample(Time raw) noexcept;
};
} // namespace research
