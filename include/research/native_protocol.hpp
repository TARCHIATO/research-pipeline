#pragma once
#include "research/sha256.hpp"
#include "research/source_journal.hpp"
#include <filesystem>
#include <string>
namespace research::native_protocol {
using Digest = provenance::Digest;
inline constexpr std::uint32_t schema = 1;
inline constexpr std::size_t families = 8, candidate_count = 13, max_cases = 384;
enum class Role : std::uint8_t { public_fixture, reserved_synthetic };
enum class Cohort : std::uint8_t { train, validation, reserved };
enum class Policy : std::uint8_t { cash, simple, learned };
struct Candidate final {
    std::uint32_t id{};
    Policy policy{};
    Quantity limit{};
    std::uint32_t ridge_ppb{};
    bool selectable{};
};
struct Design final {
    std::uint32_t version{schema};
    Role role{};
    Digest campaign{}, seed_commit{}, creator_source{};
    constexpr bool operator==(const Design&) const noexcept = default;
};
[[nodiscard]] const std::array<Candidate, candidate_count>& candidates() noexcept;
[[nodiscard]] std::uint32_t mask(Cohort) noexcept;
[[nodiscard]] std::uint32_t per_family(Cohort) noexcept;
[[nodiscard]] std::uint32_t cases(Cohort) noexcept;
[[nodiscard]] Result<Time> epoch(Cohort, std::uint32_t family, std::uint32_t ordinal) noexcept;
[[nodiscard]] SourceConfig profile();
[[nodiscard]] std::string specification();
[[nodiscard]] bool valid(const Design&) noexcept;
[[nodiscard]] std::string encode(const Design&);
[[nodiscard]] Result<Design> decode(std::string_view);
[[nodiscard]] Digest commitment(const Design&);
[[nodiscard]] Result<Digest> case_key(const Design&, const Digest& root, Cohort,
                                      std::uint32_t family, std::uint32_t ordinal);
[[nodiscard]] Result<Digest> bootstrap_key(const Design&, const Digest& root);
[[nodiscard]] Result<std::uint64_t> draw(const Digest&, std::uint64_t counter,
                                         std::uint64_t modulus) noexcept;
struct Binding final {
    Digest source{}, generator{}, evaluator{}, runtime{}, conformance{};
    constexpr bool operator==(const Binding&) const noexcept = default;
};
enum class Phase : std::uint8_t {
    frozen,
    active,
    training,
    trained,
    validation,
    selected,
    reserved,
    complete,
    stopped,
    failed
};
enum class Kind : std::uint8_t {
    activate = 1,
    begin,
    issue,
    complete_case,
    finish_train,
    select,
    finish_reserved,
    fail_case,
    issue_fit,
    complete_fit,
    fail_fit
};
struct Record final {
    std::uint64_t sequence{};
    Kind kind{};
    Cohort cohort{};
    std::uint32_t family{}, ordinal{}, candidate{}, baseline{}, fit_count{}, trajectories{},
        evaluations{}, exposure_gap_ppm{};
    Digest artifact{}, secondary{};
    Binding binding{};
    constexpr bool operator==(const Record&) const noexcept = default;
};
struct State final {
    Phase phase{Phase::frozen};
    std::uint64_t sequence{};
    std::uint32_t issued{}, completed{}, candidate{}, baseline{};
    Digest models{}, selection{}, results{}, training_data{};
    Binding binding{};
    std::array<std::uint8_t, 3> fit_tickets{};
    std::array<Digest, 3> model_artifacts{};
    std::array<std::uint8_t, max_cases> tickets{};
    std::array<Digest, max_cases> artifacts{};
    constexpr bool operator==(const State&) const noexcept = default;
};
class Machine final {
    State state_{};

  public:
    [[nodiscard]] Status apply(const Record&) noexcept;
    [[nodiscard]] const State& state() const noexcept {
        return state_;
    }
    [[nodiscard]] bool can_issue(Cohort, std::uint32_t, std::uint32_t) const noexcept;
    [[nodiscard]] bool can_replay(Cohort, std::uint32_t, std::uint32_t, Digest) const noexcept;
};
struct Bytes final {
    std::array<std::byte, 320> bytes{};
    std::size_t size{};
    [[nodiscard]] std::span<const std::byte> view() const noexcept {
        return {bytes.data(), size};
    }
};
[[nodiscard]] Digest model_bundle(Digest data, const std::array<Digest, 3>& models) noexcept;
[[nodiscard]] Result<Bytes> encode_record(const Record&) noexcept;
[[nodiscard]] Result<Record> decode_record(std::span<const std::byte>) noexcept;
struct GoalEvidence final {
    std::uint32_t trajectories{}, replicates{}, exposure_gap_ppm{}, coverage_ppm{};
    std::uint64_t censored{}, hard_faults{};
    bool sharpe_defined{}, intervals_valid{};
    double net_mean_lower{}, sharpe_delta_lower{}, mdd_delta_upper{};
    double mdd95_delta{}, worst_mdd_delta{};
};
enum class Goal : std::uint8_t { inconclusive, not_demonstrated, criteria_met };
// Consumes audited evaluator bounds; does not compute bootstrap or close G2.
[[nodiscard]] Goal assess_goal(const GoalEvidence&) noexcept;
struct Frozen final {
    Design design{};
    Digest external{};
};
// No data generation. A fresh random root is committed for reserved designs.
[[nodiscard]] Frozen freeze(const std::filesystem::path& new_directory, Role,
                            std::string_view source_inventory);
[[nodiscard]] Frozen load(const std::filesystem::path&, Digest external);
[[nodiscard]] Digest file_sha256(const std::filesystem::path&);
class Ledger final {
    int fd_{-1};
    std::uint64_t offset_{}, chain_{};
    bool poisoned_{};
    Frozen frozen_{};
    Digest root_{};
    Machine machine_{};
    Ledger(const std::filesystem::path&, Frozen, const Digest&, bool create);

  public:
    ~Ledger();
    Ledger(const Ledger&) = delete;
    Ledger& operator=(const Ledger&) = delete;
    [[nodiscard]] static std::unique_ptr<Ledger> open(const std::filesystem::path&,
                                                      Digest external);
    [[nodiscard]] static std::unique_ptr<Ledger> create(const std::filesystem::path&,
                                                        Digest external);
    // Commits and fsyncs before returning a key. Duplicate tickets are rejected.
    [[nodiscard]] Result<Digest> append(const Record&);
    [[nodiscard]] Result<Digest> replay(Cohort, std::uint32_t, std::uint32_t,
                                        Digest artifact) const;
    [[nodiscard]] const State& state() const noexcept {
        return machine_.state();
    }
};
} // namespace research::native_protocol
