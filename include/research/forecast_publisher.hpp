#pragma once
#include "research/forecast_model.hpp"
#include "research/simulation.hpp"
namespace research::learning {
// Offline construction verifies the exact canonical artifact against config.
// Publishing is const, fixed-size and allocation-free. The caller obtains
// features causally from the same Observation stream as SessionEngine.
/** Publish model-derived forecasts under availability, version and lifetime guards. */
class ForecastPublisher final {
    Model model_{};
    PipelineConfig config_{};
    bool ready_{};

  public:
    ForecastPublisher(std::string_view canonical_model, PipelineConfig);
    [[nodiscard]] bool ready() const noexcept {
        return ready_;
    }
    [[nodiscard]] PublishedForecast publish(const data::FeatureState&, Time,
                                            std::uint64_t observation_event) const noexcept;
};
} // namespace research::learning
