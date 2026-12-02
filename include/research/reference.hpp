#pragma once
#include "research/economic_study.hpp"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace research::reference {
enum class Use : std::uint8_t { offline_research, live_trading };
enum class Role : std::uint8_t { signal, null_control };
enum class ReplaySet : std::uint8_t { public_validation, consumed_test };
struct File final {
    std::string name, sha256;
    std::uint64_t size{};
    bool operator==(const File&) const = default;
};
struct Manifest final {
    std::string producer_source, producer_build, materializer_source;
    std::size_t points{};
    std::vector<File> files;
    bool operator==(const Manifest&) const = default;
};
[[nodiscard]] std::vector<std::string> payload_names();
[[nodiscard]] std::string encode_manifest(const Manifest&);
[[nodiscard]] Result<Manifest> decode_manifest(std::string_view);
class Frozen final {
    Manifest manifest_{};
    std::string commitment_;
    std::array<std::string, 2> models_{};
    std::array<PipelineConfig, 4> configs_{};
    std::array<std::uint64_t, 8> consumed_seeds_{};
    Frozen() = default;
    friend Frozen load(const std::filesystem::path&, std::string_view, Use);

  public:
    [[nodiscard]] const Manifest& manifest() const noexcept {
        return manifest_;
    }
    [[nodiscard]] std::string_view commitment() const noexcept {
        return commitment_;
    }
    [[nodiscard]] const std::array<std::uint64_t, 8>& consumed_seeds() const noexcept {
        return consumed_seeds_;
    }
    [[nodiscard]] std::string_view model(Role) const;
    [[nodiscard]] const PipelineConfig& config(Role, economic::Policy) const;
    [[nodiscard]] std::unique_ptr<economic::Runner> make_runner(Role, economic::Policy) const;
};
// Offline packaging and loading. The expected commitment is supplied by the
// caller; hashing a manifest does not authenticate its owner or prove trading
// suitability. Frozen contains cached model/config/seed values for replay.
[[nodiscard]] std::string create(const std::filesystem::path& delivery,
                                 const std::filesystem::path& producer_archive,
                                 const std::filesystem::path& new_bundle);
[[nodiscard]] Frozen load(const std::filesystem::path& bundle, std::string_view expected,
                          Use = Use::offline_research);
void replay(const Frozen&, ReplaySet, const std::filesystem::path& new_output);
} // namespace research::reference
