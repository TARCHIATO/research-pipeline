#pragma once

#include "FilteredMartingaleEngine.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <stdexcept>

namespace macro_scale_bridge::replay {

struct ReplayConfig final {
    EngineConfig engine{};
    std::size_t robust_sample_stride{1000U};
    double maximum_robust_relative_error{0.05};
};

struct ReplayReport final {
    std::uint64_t rows{};
    std::uint64_t accepted_ticks{};
    std::uint64_t rejected_ticks{};
    std::uint64_t ready_ticks{};
    std::uint64_t not_ready_ticks{};
    std::uint64_t gap_resets{};
    std::uint64_t parity_failures{};
    std::uint64_t robust_samples{};
    std::uint64_t long_signals{};
    std::uint64_t short_signals{};
    std::uint64_t noise_signals{};
    std::uint64_t buy_volatility_signals{};
    std::uint64_t sell_volatility_signals{};
    std::uint64_t neutral_volatility_signals{};
    double mean_robust_relative_error{};
    double worst_robust_relative_error{};
    bool qualified{};
};

class ReplayError final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

[[nodiscard]] ReplayReport run_market_replay(
    std::istream& input,
    const ReplayConfig& config = {});

}  // namespace macro_scale_bridge::replay
