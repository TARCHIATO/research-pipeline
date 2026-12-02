#pragma once
#include "research/features.hpp"
namespace research::native_features {
inline constexpr std::uint32_t schema = 1;
// Account images are complete; feature history resets at source snapshots only.
inline constexpr char contract[] = "RPNATIVEFEATURE001;BBO;source-snapshot-reset;four-indicator-"
                                   "OFI;account-stamp-preserved;canonical-label-stamp;no-model";
struct State final {
    data::FeatureState features{};
    std::uint64_t observations{}, barriers{};
    bool snapshot_required{true}, first{}, feature_reset{};
};
class Stream final {
    data::FeatureEngine engine_;
    State state_{};

  public:
    explicit Stream(data::FeatureConfig c) noexcept : engine_(c) {}
    void invalidate() noexcept;
    void snapshot() noexcept;
    [[nodiscard]] Observation adapt(Observation) const noexcept;
    void observe(const Observation&, Time) noexcept;
    [[nodiscard]] const State& state() const noexcept {
        return state_;
    }
    [[nodiscard]] data::FeatureState canonical() const noexcept;
};
// Default observer has no state and compiles away from production replay.
struct Ignore final {
    void invalidate(std::uint64_t, Time) noexcept {}
    void snapshot(std::uint64_t, Time) noexcept {}
    void observe(std::uint64_t, std::uint64_t, const Observation&, Time) noexcept {}
};
} // namespace research::native_features
