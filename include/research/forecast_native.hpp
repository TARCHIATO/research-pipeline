#pragma once
#include "research/forecast_publisher.hpp"
#include "research/native_features.hpp"
namespace research::native_forecast {
inline constexpr std::size_t maximum_model_bytes = 8192;
// Canonical artifact belongs to the immutable source configuration, never a path.
struct Config final {
    bool enabled{};
    std::uint16_t model_size{};
    std::array<char, maximum_model_bytes> model{};
    [[nodiscard]] std::string_view artifact() const noexcept {
        return model_size <= model.size() ? std::string_view(model.data(), model_size)
                                          : std::string_view{};
    }
};
[[nodiscard]] Status validate(const Config&, const PipelineConfig&) noexcept;
struct State final {
    data::FeatureState features{};
    PublishedForecast publication{};
    std::uint64_t observations{}, publications{}, barriers{};
    bool snapshot_required{true}, first{}, feature_reset{};
};
// Offline model validation allocates. All market-path methods are fixed-size,
// bounded and noexcept; the native book remains the market authority.
class Producer final {
    native_features::Stream features_;
    learning::ForecastPublisher publisher_;
    State state_{};
    void sync() noexcept;

  public:
    Producer(const Config&, const PipelineConfig&);
    void invalidate() noexcept;
    void snapshot() noexcept;
    [[nodiscard]] Observation adapt(Observation) const noexcept;
    [[nodiscard]] PublishedForecast observe(const Observation&, Time, std::uint64_t) noexcept;
    [[nodiscard]] const State& state() const noexcept {
        return state_;
    }
};
} // namespace research::native_forecast
