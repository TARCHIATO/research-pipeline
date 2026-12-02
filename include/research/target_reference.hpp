#pragma once
#include "research/ablation.hpp"
#include <array>
#include <string_view>
namespace research::target_reference {
enum class Use : std::uint8_t { offline_research, live_trading };
enum class Role : std::uint8_t { complete, fixed_sign, without_costs, without_prudence, zero_mean };
enum class Cohort : std::uint8_t { public_validation, consumed_test };
struct File final {
    std::string name, sha256;
    std::uint64_t size{};
    bool operator==(const File&) const = default;
};
struct Manifest final {
    std::string producer_source, producer_build, materializer_source, math_contract;
    std::vector<File> files;
    bool operator==(const Manifest&) const = default;
};
[[nodiscard]] std::vector<std::string> payload_names();
[[nodiscard]] std::string encode_manifest(const Manifest&);
[[nodiscard]] Result<Manifest> decode_manifest(std::string_view);
[[nodiscard]] std::string_view arithmetic_contract() noexcept;
class Frozen final {
    Manifest manifest_{};
    std::string commitment_, expected_core_, expected_summary_;
    std::array<std::uint64_t, 8> seeds_{};
    std::array<std::array<PipelineConfig, 5>, 2> configs_{};
    std::array<std::array<unsigned, 5>, 2> policies_{};
    std::array<std::array<std::vector<Observation>, 2>, 8> quotes_{};
    std::array<std::array<std::uint64_t, 5>, 2> validation_exposure_{};
    Frozen() = default;
    friend Frozen load(const std::filesystem::path&, std::string_view, Use);
    friend void replay(const Frozen&, Cohort, const std::filesystem::path&);

  public:
    [[nodiscard]] const Manifest& manifest() const noexcept {
        return manifest_;
    }
    [[nodiscard]] std::string_view commitment() const noexcept {
        return commitment_;
    }
    [[nodiscard]] const PipelineConfig&
        config(Role, ablation::Family = ablation::Family::informative) const;
    [[nodiscard]] unsigned policy(Role, ablation::Family = ablation::Family::informative) const;
    [[nodiscard]] std::unique_ptr<ablation::Runner>
        make_runner(Role, ablation::Family = ablation::Family::informative) const;
    [[nodiscard]] CostDecision decide(const Account&, const Forecast&, const Observation&, Time,
                                      const Permission&) const noexcept;
};
[[nodiscard]] std::string create(const std::filesystem::path& producer_delivery,
                                 const std::filesystem::path& producer_archive,
                                 const std::filesystem::path& new_bundle);
[[nodiscard]] Frozen load(const std::filesystem::path&, std::string_view expected,
                          Use = Use::offline_research);
void replay(const Frozen&, Cohort, const std::filesystem::path& new_output);
} // namespace research::target_reference
