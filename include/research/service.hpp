#pragma once
#include "research/clocks.hpp"
#include <array>
namespace research {
struct ServicePolicy final {
    bool required{};
    std::uint64_t authority{};
    ClockPolicy clocks{};
    Duration heartbeat{5'000'000};
    bool require_outbox{};
};
enum class ServiceKind : std::uint8_t { boot = 1, calibration = 2, fault = 3, resume = 4 };
enum class ServicePhase : std::uint8_t { stopped, preparing, admitted, suspended };
struct ServiceCommand final {
    ServiceKind kind{ServiceKind::fault};
    std::uint64_t id{}, authority{}, boot{}, expected_boot{};
    ClockCalibration calibration{};
    Status reason{Status::unavailable};
};
struct ClockEnvelope final {
    std::uint64_t boot{}, source_domain{}, revision{};
    Time received{};
    std::uint16_t count{};
    std::array<Time, 64> raw_source{};
};
struct ServiceView final {
    std::uint64_t boot{}, command{};
    ServicePhase phase{ServicePhase::stopped};
    Status reason{Status::unavailable};
    ClockCalibration calibration{};
    Time fence{}, snapshot_time{};
    bool snapshot{};
};
class ServiceState final {
    ServicePolicy policy_{};
    ServiceView view_{};

  public:
    explicit ServiceState(ServicePolicy p) noexcept : policy_(p) {}
    [[nodiscard]] const ServiceView& view() const noexcept {
        return view_;
    }
    [[nodiscard]] const ServicePolicy& policy() const noexcept {
        return policy_;
    }
    void fault(Status reason, Time now) noexcept;
    [[nodiscard]] Status command(const ServiceCommand&, Time now) noexcept;
    [[nodiscard]] Status clock_header(const ClockEnvelope&, Time now) const noexcept;
    [[nodiscard]] Result<Time> normalize(Time raw, const ClockEnvelope&, Time now) const noexcept;
    [[nodiscard]] Status snapshot(Time observed, Time now) noexcept;
    [[nodiscard]] bool expire(Time now) noexcept;
    [[nodiscard]] Result<Time> next_wakeup(Time now) const noexcept;
};
[[nodiscard]] bool valid_service_policy(const ServicePolicy&) noexcept;
} // namespace research
