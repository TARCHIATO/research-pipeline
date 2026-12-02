#pragma once
#include "research/native_design.hpp"
#include <memory>
namespace research::native_campaign {
using Digest = provenance::Digest;
using Cohort = native_design::Cohort;
inline constexpr std::string_view contract = R"CAMPAIGN(RPNATIVECASEADAPTER061
scope E01_06_preactivation_public_rehearsal_only reserved_role_rejected_before_creating_ledger no_reserved_activation_no_fit_no_selection_no_inference
kernel identical050_Generator_step_private_friend_constructor_key_injection no_new_price_law no_root_or_key_getter no_actor_or_order_in_generator truth_evaluator_only
key SHA256_RPNATIVECASE060_newline_external_hex_newline_cohort_numeric_space_family_space_ordinal_newline_then_root32 policy_excluded public060_root_only_in061
identity native_design060_cohort_masks_ordinals_epochs train_candidate0 validation_and_reserved_candidate1_13 pending_one_at_a_time fixture_no_cross_cohort_phase_or_selected_policy_gate
budgets issue_limits_train12_validation520_reserved384 max2196_ticket_slots max916_issues max1832_records no_RAM_or_artifact_budget_claim future_actual_runner_enforcement_required
storage RPCA061_newline_header205_record109 SHA256_header_and_each_record_prev32 role0_external_source_build_contract_rootcommit no_auto_repair O_EXCL_NOFOLLOW_owner0600_dir0700_flock fsync_before_ticket_and_result directory_parent_sync_on_create
lifecycle issue_before_key_capability returned_move_only_once_generator_consumes_capability complete_nonzero_artifact_or_fail_stops_session duplicate_never_reissued pending_after_reopen_abandons_session no_key_replay no_auto_resume no_overwrite
future reserved_activation_requires_new_source_freeze_attested_runner_budgets_dataset_fits_model_commits_locked_selection_and_inference old049_and035_untouched
)CAMPAIGN";
struct Case final {
    Cohort cohort{};
    std::uint32_t family{}, ordinal{}, candidate{};
    constexpr bool operator==(const Case&) const noexcept = default;
};
[[nodiscard]] bool valid(Case) noexcept;
struct State final {
    std::uint64_t sequence{};
    std::array<std::uint32_t, 3> issued{}, completed{};
    std::array<std::uint8_t, 2196> tickets{};
    std::uint32_t pending{2196};
    bool stopped{}, abandoned{};
    constexpr bool operator==(const State&) const noexcept = default;
};
class Ledger;
class Generator;
class Ticket final {
    Case case_{};
    Digest key_{};
    bool live_{true};
    Ticket(Case c, Digest k) : case_(c), key_(k) {}
    friend class Ledger;
    friend class Generator;

  public:
    Ticket(const Ticket&) = delete;
    Ticket& operator=(const Ticket&) = delete;
    Ticket(Ticket&& other) noexcept : case_(other.case_), key_(other.key_), live_(other.live_) {
        other.live_ = false;
    }
    Ticket& operator=(Ticket&&) = delete;
    [[nodiscard]] Case id() const noexcept {
        return case_;
    }
    [[nodiscard]] Digest key_commitment() const noexcept {
        return provenance::sha256({reinterpret_cast<const char*>(key_.data()), key_.size()});
    }
};
class Generator final {
    native_scenario::Generator generator_;
    static Digest consume(Ticket&);
    Generator(native_scenario::PublicId, Digest);

  public:
    explicit Generator(Ticket&&);
    Generator(const Generator&) = delete;
    Generator& operator=(const Generator&) = delete;
    Generator(Generator&&) = delete;
    Generator& operator=(Generator&&) = delete;
    // Explicitly PUBLIC control; never accepts a caller-provided key or root.
    [[nodiscard]] static Generator public_conformance(native_scenario::PublicId);
    [[nodiscard]] Result<native_scenario::Quote> next() noexcept {
        return generator_.next();
    }
    [[nodiscard]] const native_scenario::Truth& evaluator_truth() const noexcept {
        return generator_.evaluator_truth();
    }
    [[nodiscard]] std::uint32_t position() const noexcept {
        return generator_.position();
    }
};
class Ledger final {
    int fd_{-1};
    Digest external_{}, chain_{};
    State state_{};
    bool poisoned_{};
    Ledger(const std::filesystem::path&, const std::filesystem::path&, Digest, bool);
    void append(std::uint8_t, Case, Digest);

  public:
    ~Ledger();
    Ledger(const Ledger&) = delete;
    Ledger& operator=(const Ledger&) = delete;
    [[nodiscard]] static std::unique_ptr<Ledger>
    create_fixture(const std::filesystem::path& new_directory,
                   const std::filesystem::path& frozen_fixture, Digest external);
    [[nodiscard]] static std::unique_ptr<Ledger>
    open_fixture(const std::filesystem::path&, const std::filesystem::path& frozen_fixture,
                 Digest external);
    [[nodiscard]] Ticket issue(Case);
    void complete(Case, Digest artifact);
    void fail(Case, Digest reason);
    [[nodiscard]] const State& state() const noexcept {
        return state_;
    }
};
} // namespace research::native_campaign
