#pragma once
#include "research/native_actor.hpp"
#include "research/odd_forecast.hpp"
namespace research::odd_native {
inline constexpr std::string_view contract = R"ODDN073(RPODDNATIVE073
scope L2_B03_04_B03_05_C01_05 explicit_public_adapter_only no_fit_no_Fitted063_or_private_design_import no_baseline_replacement
input canonical_RPODDFORECAST072_structural_odd_mean version72 immutable_enclosed_RPFORECAST001 existing_native_source_profile_validates_instrument_tick_latency_horizon_fee_availability_before_boot
binding wrapper_SHA256_and_native_payload_SHA256_both_retained raw_payload_exact_canonical_immutable_padded_config no_market_path_decode_or_math_change native_version72_support128_no_zero_fallback
integration actual_native_features_publication_C01_C02_M5_outbox_venue_account_financing_closeout all_original_guards_preserved no_forecast_injection_no_signal_scale_or_risk_relaxation
)ODDN073";
struct Binding final {
    native_forecast::Config forecast{};
    provenance::Digest wrapper{}, payload{};
};
// Offline, explicit conversion. Throws before boot on any rejected binding.
[[nodiscard]] Binding prepare(std::string_view canonical_wrapper, Time epoch);
} // namespace research::odd_native
