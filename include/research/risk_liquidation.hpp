#pragma once
#include "research/contracts.hpp"
namespace research::risk_liquidation {
struct Config final {
    bool enabled{};
    Quantity burst{};
    constexpr bool operator==(const Config&) const noexcept = default;
};
[[nodiscard]] bool valid(Config, Duration horizon) noexcept;
struct PaceView final {
    Status status{Status::unsupported}, next_status{Status::unavailable};
    bool initialized{}, active{};
    Time clock{}, valid_until{}, next_unit{};
    Duration horizon{};
    Quantity rate{}, burst{}, available{}, unpaced{}, paced{};
    std::uint64_t credit_lo{}, credit_hi{}; // exact asset * ns numerator
};
class Pacer final {
    __extension__ typedef unsigned __int128 Wide;
    Config config_{};
    Duration horizon_{};
    Quantity rate_{};
    Time clock_{}, until_{};
    Wide credit_{};
    Status status_{Status::unavailable};
    bool initialized_{}, active_{};

  public:
    explicit Pacer(Config c = {}, Duration h = {}) noexcept : config_(c), horizon_(h) {}
    [[nodiscard]] Status advance(Time) noexcept;
    [[nodiscard]] Status publish(Quantity capacity, Time until, Time now) noexcept;
    [[nodiscard]] Status withdraw(Time) noexcept;
    [[nodiscard]] Status reserve(Quantity, Time) noexcept;
    [[nodiscard]] PaceView view(Time) const noexcept;
    // Ideal earliest reservation of all workload, split into unit children.
    // Ignores hard rolling quota, latency, fills and future model changes.
    [[nodiscard]] Result<Duration> ideal_delay(Quantity workload, Time) const noexcept;
};
enum class Reason : std::uint8_t {
    ready,
    no_capacity,
    live_commitments,
    quota_release,
    beyond_validity,
    exceeds_horizon,
    unavailable,
    numeric
};
struct Forecast final {
    Status status{Status::unsupported}, pacing_status{Status::unsupported};
    Reason reason{Reason::unavailable};
    Quantity workload{}, capacity{}, quota_remaining{};
    Duration horizon{}, steady_duration{}, pacing_delay{};
    Money stress_loss{};
    bool steady_defined{}, pacing_defined{}, steady_within_horizon{}, beyond_validity{},
        live_commitments{}, quota_release_required{};
};
// Constant-volume-rate scenario, not a promise that the venue fills by this time.
[[nodiscard]] Forecast forecast(Quantity workload, Quantity capacity, Quantity quota_used,
                                Duration horizon, Money stress_loss, bool live_commitments,
                                const Pacer*, Time) noexcept;
} // namespace research::risk_liquidation
