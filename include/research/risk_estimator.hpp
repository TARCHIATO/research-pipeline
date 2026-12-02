#pragma once
#include "research/risk_budget.hpp"
namespace research::risk_estimator {
inline constexpr std::size_t max_window = 256, image_size = 161;
enum class VolumeMode : std::uint8_t { observed_trades, declared_scenario };
struct Config final {
    Identity identity{1, 1, 1};
    std::uint64_t source{28}, version{1};
    std::uint32_t window{32}, minimum_returns{8};
    Duration cadence{100000000}, risk_horizon{1000000000}, liquidation_horizon{5000000000},
        ttl{250000000};
    Price sigma_floor{1000}, sigma_ceiling{10000000}, stress_floor{1000};
    std::uint32_t stress_multiplier_ppm{3000000};
    Quantity volume_floor{}, volume_ceiling{max_policy_quantity};
    std::uint32_t volume_haircut_ppm{500000};
    Quantity declared_volume{};
    VolumeMode volume_mode{VolumeMode::observed_trades};
    Money fee_per_asset{100};
    Price exit_cost_floor{1000};
    constexpr bool operator==(const Config&) const noexcept = default;
};
struct Sample final {
    Observation quote{};
    Time interval_begin{};
    Quantity interval_market_volume{};
    bool volume_complete{};
    constexpr bool operator==(const Sample&) const noexcept = default;
};
enum class Reason : std::uint8_t {
    none,
    warming,
    not_started,
    invalid_config,
    broken_stream,
    stale,
    future,
    sigma_above_ceiling,
    numeric
};
enum Flag : std::uint32_t {
    sigma_floored = 1U,
    volume_capped = 2U,
    volume_below_floor = 4U,
    declared_capacity = 8U
};
struct Estimate final {
    Status status{Status::unavailable};
    Reason reason{Reason::not_started};
    risk_budget::Inputs inputs{}; // populated only on success
    std::uint32_t returns{}, flags{};
    Time begin{}, end{};
    Price raw_sigma{};
    Quantity raw_volume{}, haircutted_volume{};
    std::uint64_t squared_hi{}, squared_lo{}, volume_hi{}, volume_lo{};
};
namespace detail {
__extension__ typedef unsigned __int128 Wide;
}
class Estimator final {
    struct Entry {
        detail::Wide square{};
        std::uint64_t volume{};
    };
    Config config_{};
    std::array<Entry, max_window> ring_{};
    detail::Wide squares_{}, volumes_{};
    std::uint32_t next_{}, count_{};
    Observation latest_{};
    Sample last_sample_{};
    Time clock_{};
    Status fault_{Status::ok};
    bool started_{}, sampled_{};
    [[nodiscard]] Status break_stream(Status) noexcept;

  public:
    explicit Estimator(Config c) noexcept : config_(c) {}
    [[nodiscard]] const Config& config() const noexcept {
        return config_;
    }
    // Explicit bootstrap/recovery. Never interpolates missing observations.
    [[nodiscard]] Status restart(const Observation&, Time) noexcept;
    [[nodiscard]] Status push(const Sample&, Time) noexcept;
    [[nodiscard]] Estimate read(Time) const noexcept;
};
[[nodiscard]] Status validate(const Config&) noexcept;
[[nodiscard]] Result<std::array<std::byte, image_size>> encode(const Config&) noexcept;
[[nodiscard]] Result<Config> decode(std::span<const std::byte>) noexcept;
} // namespace research::risk_estimator
