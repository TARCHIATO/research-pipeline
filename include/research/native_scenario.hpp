#pragma once
#include "research/native_protocol.hpp"
namespace research::native_campaign {
class Generator;
}
namespace research::native_scenario {
inline constexpr std::string_view contract = R"SCENARIO(RPNATIVEEXOGENOUS001
scope public_conformance_only no_reserved_key_API no_actor_orders no_economic_evaluation
compatibility completes049_ambiguities requires_new_experiment_freeze_before_any_train_validation_reserved_generation preserves049_design_unactivated
family null persistent weak decay inverted clustered_volatility adverse_gap thinning_liquidity
public_key SHA256_RPNATIVEPUBLIC050_newline_contractSHAhex_newline_family_space_ordinal_newline ordinals0_31
clock epoch_ge1000000000 step1000000 available_event_plus205 warmup65636 score10000 liquidation5000
warmup mid_floor_tick_div100_mod5 bid1000 ask100 executed_total1 no_random_draw no_fit_no_orders
initial_latent lane3_mod2_zero_means_minus1_else_plus1 mid_continues_last_warmup
lanes SHA256_counter049_rejection counter8_times_score_index_plus_lane eight_lanes_every_stochastic_tick mod1000 except_initial_sign_mod2 flip0 move1 direction2 initial_sign3 volume4 reserved5_6_7
order price_using_previous_latent then_flip_if_lane0_lt1 then_depth_using_current_latent
bias_permille null0 weak50 persistent_decay_inverted_cluster_gap_thin150 decay_floor150_times_max5000_minus_s_0_div5000
move_permille20 cluster100_when_floor_s_div500_mod2_eq1 includes_liquidation direction_up_lane2_lt500_plus_bias_times_previous_latent
price gap_minus32_times_previous_latent_at_s5000_gap_family_then_reflect_once_outside_minus64_plus64
depth normal_bid550_plus300signal_ask550_minus300signal thin_bid10_plus6signal_ask10_minus6signal_s5000_le_s_lt7000 inverted_signal_reversed_s_ge5000_including_liquidation
spread normal2 score_stress8_when_cluster_highblock_or_gap_s5000_5100_or_thin_s5000_7000 liquidation_always2
volume normal10 thin_score0 warmup1 split_bid_floor_total_div2_capped_previous_bid_then_residual_ask_cap_and_reallocate_to_bid no_volume_above_previous_depth
liquidation keeps_family_price_law_and_latent restores_depth1100_flow10_spread2
native actual_M1_execute_old_stock_then_replace_or_add_if_fully_executed bid_then_ask canonical_producer_timestamp0 source_subns0_1_2_3 quote_contains_no_latent_family_key
truth evaluator_only_current_latent_previous_latent_bias_move_gate_gap_reflection no_truth_in_SourceInput
)SCENARIO";
inline constexpr std::uint32_t warmup = 65636, score = 10000, liquidation = 5000;
inline constexpr std::uint32_t total = warmup + score + liquidation;
inline constexpr std::uint64_t cadence = 1000000;
enum class Family : std::uint8_t {
    null,
    persistent,
    weak,
    decay,
    inverted,
    clustered_volatility,
    adverse_gap,
    thinning_liquidity
};
enum class Segment : std::uint8_t { warmup, score, liquidation };
// This increment exposes only reproducible PUBLIC conformance cases. No API
// accepts a reserved root, Ledger ticket or experiment case key.
struct PublicId final {
    Family family{};
    std::uint32_t ordinal{};
    Time epoch{1000000000};
};
[[nodiscard]] bool valid(PublicId) noexcept;
[[nodiscard]] provenance::Digest public_key(PublicId);
struct Quote final {
    std::uint32_t tick{};
    Segment segment{};
    Time event{}, available{};
    std::int64_t bid{}, ask{}; // Economic ticks, not money or native mantissas.
    std::uint64_t bid_size{}, ask_size{}, executed_bid{}, executed_ask{};
    constexpr bool operator==(const Quote&) const noexcept = default;
};
// Kept by the evaluation owner. Not a member of Quote or SourceInput.
struct Truth final {
    std::int32_t previous_latent{}, latent{}, bias{}, move_rate{}, proposed_delta{}, gap{};
    bool reflected{}, stress{};
    constexpr bool operator==(const Truth&) const noexcept = default;
};
[[nodiscard]] bool valid(const Quote&) noexcept;
struct Bytes final {
    std::array<std::byte, 80> bytes{};
    std::size_t size{};
    [[nodiscard]] std::span<const std::byte> view() const noexcept {
        return {bytes.data(), size};
    }
};
[[nodiscard]] Result<Bytes> encode(const Quote&) noexcept;
[[nodiscard]] Result<Quote> decode(std::span<const std::byte>) noexcept;
class Generator final {
    PublicId id_{};
    provenance::Digest key_{};
    std::uint32_t next_{};
    std::int32_t mid_{}, latent_{};
    std::uint64_t previous_bid_{1000}, previous_ask_{100};
    Truth truth_{};
    Status fault_{Status::ok};
    Generator(PublicId, provenance::Digest);
    friend class research::native_campaign::Generator;

  public:
    explicit Generator(PublicId);
    [[nodiscard]] Result<Quote> next() noexcept;
    [[nodiscard]] const Truth& evaluator_truth() const noexcept {
        return truth_;
    }
    [[nodiscard]] std::uint32_t position() const noexcept {
        return next_;
    }
    [[nodiscard]] Status status() const noexcept {
        return fault_;
    }
};
// Real M1 ownership and normalized export. Takes observable quotes only.
// It emits no account orders, fills, learned forecasts or venue decisions.
class Emitter final {
    PublicId id_{};
    lob::domain::SourceIdentity source_{};
    LobEngine book_{64, 64, nullptr, 64, 1U << 17U};
    protocol::StockDirectory directory_{};
    core::InterpretationExportGate gate_{{true, 64, 2, true, true, true, true, true}};
    std::uint64_t feed_{}, next_id_{100}, bid_id_{}, ask_id_{};
    std::uint64_t bid_size_{1000}, ask_size_{100};
    std::uint32_t next_{};
    bool snapshotted_{}, poisoned_{};
    core::InterpretationEvent marker_{};
    [[nodiscard]] lob::domain::SourceContext context(Time);
    void apply(const lob::domain::NormalizedEvent&, bool export_record);
    [[nodiscard]] core::InterpretationEvent consume();
    [[nodiscard]] core::InterpretationEvent execute(bool bid, std::uint64_t quantity, Time);
    [[nodiscard]] core::InterpretationEvent replace(bool bid, std::int64_t ticks,
                                                    std::uint64_t quantity, Time);

  public:
    explicit Emitter(PublicId);
    [[nodiscard]] SourceInput snapshot();
    [[nodiscard]] SourceInput append(const Quote&);
    [[nodiscard]] std::uint32_t position() const noexcept {
        return next_;
    }
};
} // namespace research::native_scenario
