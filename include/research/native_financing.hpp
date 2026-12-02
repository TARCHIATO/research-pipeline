#pragma once
#include "research/accounting.hpp"
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
namespace research {
struct Account;
}
namespace research::native_financing {
inline constexpr std::string_view contract = R"FINANCE(RPNATIVEFINANCING001
scope supplemental_to_actor053_model054_closeout055 public_conformance_no_fit_no_selection_no_reserved_data no_evaluator_no_actor_WAL
configuration opt_in_immutable_enabled_year_interval_debit_credit_borrow_ppb separate_canonical_binary33_before_boot_source_config_unchanged_future_binding_must_include_finance_artifact
calendar start_at_score_first_available stop_no_later_than_liquidation_end actual_finish_at_last_account_time_no_future_quote_or_fill warmup_not_financed
principal settled_cash_debt_max_minus_cash0 credit_max_cash0_including_short_proceeds no_reserved_cash_subtraction borrow_max_minus_position0_times_last_accepted_ask no_hidden_collateral_or_rebate_rule
integration before_every_account_event using_pre_event_account_and_previous_accepted_ask piecewise_constant_left_continuous integer_ppb_nanoseconds_ACT_year_declared
math existing_CashAccrual128 cumulative_exact_fractions_across_all_segments_and_posting_windows round_ties_to_even_cumulative_total_minus_already_posted no_per_tick_rounding no_floating_cash_math
posting fixed_interval_multiple_of_quote_cadence aligned_to_score_start three_ordered_categories_debit_credit_borrow zero_amount_explicit all_periods_disjoint per_category existing_cash_posting_source_identity_and_codecs
clock drain_prior_arrivals_then_due_finance_before_quote_at_tie quote_then_due_arrivals_then_intent_then_risk no_source_reentry accrue_before_account_events_and_due_postings
compounding actual_posted_cash_only next_interval_includes_posted_interest_fees_and_borrow_cost not_unposted_fraction no_retroactive_balance_or_mark
capacity preflight_ceil_horizon_div_interval_times3_le8192 horizon_le_year no_rollover_or_silent_drop atomic_advance next_posting_ack_only_after_accepted_fact partial_batch_remaining_visible_fault_latches_no_retry
finish healthy_force_partial_to_current_account_time_only fault_no_extra_posting no_invented_elapsed_time idempotent diagnostic_unposted_and_through_retained
compatibility disabled_exact_zero_config no_extra_source_event_or_account_time legacy_source_bytes_and_digests preserved no_core_math_or_frozen_module_change
fixture ACT365F_synthetic_declared_rates_credit2pct_debit5pct_borrow10pct not_broker_terms positive_cash_and_short_actor_cases debt_unit_conformance
activation requires_new_E01_05_design_including050_051_052_053_054_055_056_and_evaluator_before_experimental_data G2_open
)FINANCE";
struct Config final {
    bool enabled{};
    Duration year{}, interval{};
    std::uint32_t debit_ppb{}, credit_ppb{}, borrow_ppb{};
    constexpr bool operator==(const Config&) const noexcept = default;
};
inline constexpr Duration act365f{31536000000000000ULL};
inline constexpr std::uint64_t maximum_postings = 8192;
[[nodiscard]] bool valid(Config) noexcept;
[[nodiscard]] bool valid_binding(Config, Identity, std::uint64_t source, Time begin,
                                 Time end) noexcept;
struct Bytes final {
    std::array<std::byte, 33> bytes{};
    constexpr bool operator==(const Bytes&) const noexcept = default;
};
[[nodiscard]] Result<Bytes> encode(Config) noexcept;
[[nodiscard]] Result<Config> decode(std::span<const std::byte>) noexcept;
struct State final {
    Time through{}, posted_through{}, next_due{};
    std::array<Money, 3> rounded{}, posted{}, unposted{};
    std::uint64_t postings{}, periods{};
    bool pending{};
    constexpr bool operator==(const State&) const noexcept = default;
};
// Account is supplied immediately BEFORE each actual event; ask is the last
// accepted mark BEFORE that event. No callbacks or allocations in this producer.
class Producer final {
    Config config_{};
    Identity identity_{};
    std::uint64_t source_{};
    Time begin_{}, end_{}, through_{}, posted_through_{};
    std::array<CashAccrual, 3> accrual_;
    std::array<Money, 3> paid_{};
    std::array<CashPosting, 3> batch_{};
    std::uint64_t postings_{}, periods_{};
    unsigned cursor_{3};

  public:
    explicit Producer(Config, Identity, std::uint64_t source, Time begin, Time end);
    [[nodiscard]] Status advance(Time, const Account&, Price previous_ask) noexcept;
    [[nodiscard]] Status prepare(Time) noexcept;
    [[nodiscard]] Result<CashPosting> next() const noexcept;
    [[nodiscard]] Status accept(const CashPosting&) noexcept;
    [[nodiscard]] State state() const noexcept;
};
} // namespace research::native_financing
