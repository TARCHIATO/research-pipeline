#pragma once
#include "research/native_scenario.hpp"
#include "research/outbox.hpp"
namespace research::native_venue {
inline constexpr std::string_view contract = R"VENUE(RPNATIVEIOC001
scope deterministic_public_conformance_no_reserved_keys_no_policy_no_economic_campaign no_queue no_self_impact counterfactual_actor_capacity_separate
activation requires_new_experiment_freeze_including050_and051_before_train_validation_reserved
profile identity1_1_1 latency100000000 tick10000 fee1000 maximum_child4 top_ppm100000 flow_ppm100000 bucket_cap10 reconciliation_source9
clock contiguous050_quotes_tick0_required quote_before_arrival_at_tie reject_skipped_due_before_new_quote received_handoff_within_current_quote_interval at_ge_last_operation
admission only_order_IOC nonzero_attempt_reference_payload_hash reference_equals_order_id identity_match positive_quantity_le_max_child limit_positive_fee_cap_nonnegative handoff_ge_order_sent handoff_le_valid_until latency_from_actual_handoff_not_reservation_time
retention4096_orders4096_attempts session_lifetime duplicate_identical_command_and_handoff_no_resource_change conflicting_reuse_rejected no_eviction
liquidity warmup_orders_forbidden_and_flow_credit_zero score_liquidation_credit_add_known_quote_executed_total_times_flow_ppm cap_bucket_lots_times1000000 integer_fraction_retained
stock floor_current_opposite_depth_times_top_ppm_div1000000 reset_only_new_quote duplicate_quote_no_reset independent_buy_sell_stock_shared_flow_bucket
arrival resolve_earliest_due_exact_time FIFO_by_admission_on_equal_due quote_must_cover_arrival_no_forward_fill_before_next_quote_due_due_at_next_quote_requires_publish_first
price current_ask_buy_current_bid_sell limit_respected fee_cap_respected no_posthoc_price fees_quantity_times_fee
execution min_requested_side_stock_floor_shared_credit_div1000000 consume_only_filled_stock_and_credit zero_fill_preserves_resources IOC_terminal_no_later_match
facts accepted_then_optional_fill_then_order_closure existing_event_schema closure_expected_filled_equals_IOC_fill stable_ids_from_admission_ordinal no_fill_or_closure_without_received_order facts_are_not_risk_authorization
expiry valid_until_is_handoff_deadline_not_fill_deadline residual_closure_at_arrival releases_pending_reservations all_facts_remain_bookable_after_signal_expiry
failure bounded_capacity_arithmetic_clock_and_market_gaps_fail_closed_no_state_change cancellations_unsupported_pending_at_case_end_reported_by_future_evaluator
)VENUE";
inline constexpr std::size_t capacity = 4096;
struct Config final {
    Identity identity{1, 1, 1};
    Duration latency{100000000};
    Price tick{10000};
    Money fee_per_asset{1000};
    Quantity maximum_child{4};
    std::uint32_t top_ppm{100000}, flow_ppm{100000};
    std::uint64_t bucket_lots{10}, reconciliation_source{9};
    constexpr bool operator==(const Config&) const noexcept = default;
};
[[nodiscard]] bool valid(const Config&) noexcept;
enum class Reason : std::uint8_t { filled, partial, no_flow, no_stock, limit, fee };
struct Settlement final {
    std::uint64_t ordinal{}, order{};
    Time handoff{}, arrival{};
    std::uint32_t quote_tick{};
    Time quote_available{};
    Side side{};
    Quantity requested{}, filled{};
    Price quote_price{};
    Reason reason{};
    std::uint64_t stock_before{}, stock_after{}, credit_before{}, credit_after{};
    Fill fill{};
    OrderClosure closure{};
    constexpr bool operator==(const Settlement&) const noexcept = default;
};
struct Facts final {
    std::array<Event, 3> events{};
    std::size_t size{};
};
// Pure encoding of a verified settlement. The caller still books every fact
// through its own source/account WAL; no risk admission is granted here.
[[nodiscard]] Result<Facts> facts(const Settlement&, std::uint64_t first_sequence) noexcept;
struct View final {
    bool market_known{};
    Time clock{};
    std::uint32_t tick{};
    std::uint64_t buy_stock{}, sell_stock{}, credit_micro{}, admitted{}, completed{},
        filled_quantity{}, pending{};
    constexpr bool operator==(const View&) const noexcept = default;
};
class Venue final {
    struct Ticket {
        DispatchCommand command{};
        Time handoff{}, due{};
        std::uint64_t ordinal{};
        bool complete{};
        Settlement result{};
    };
    struct Due {
        Time at{};
        std::uint64_t ordinal{}, order{};
    };
    struct Later {
        bool operator()(const Due&, const Due&) const noexcept;
    };
    Config config_{};
    native_scenario::Quote quote_{};
    View view_{};
    FixedTable<Ticket, capacity> orders_{};
    FixedTable<std::uint64_t, capacity> attempts_{};
    std::array<Due, capacity> heap_{};
    std::size_t count_{};

  public:
    explicit Venue(Config = {});
    [[nodiscard]] Status publish(const native_scenario::Quote&) noexcept;
    [[nodiscard]] Status receive(const DispatchCommand&, Time actual_handoff) noexcept;
    [[nodiscard]] Result<Settlement> settle(Time exact_arrival) noexcept;
    [[nodiscard]] Result<Time> next_due() const noexcept;
    [[nodiscard]] const Settlement* result(std::uint64_t order) const noexcept;
    [[nodiscard]] const View& view() const noexcept {
        return view_;
    }
    [[nodiscard]] const Config& config() const noexcept {
        return config_;
    }
};
} // namespace research::native_venue
