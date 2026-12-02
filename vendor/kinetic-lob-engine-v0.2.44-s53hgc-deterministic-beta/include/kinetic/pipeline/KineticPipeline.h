#pragma once

#include "kinetic/features/FeatureEngine.h"
#include "kinetic/features/MultiHorizonPressure.h"
#include "kinetic/features/OfiDeploymentGate.h"
#include "kinetic/features/PressureDeploymentGate.h"
#include "kinetic/grid/CircularGrid.h"
#include "kinetic/pde/BoundedPdeStepper.h"
#include "kinetic/pde/OperatorSplitSolver.h"
#include "kinetic/pde/PdeAcceptanceGate.h"
#include "kinetic/pde/PdeForcingModel.h"
#include "kinetic/pipeline/DensityEvaluationScheduler.h"
#include "kinetic/sequencing/SequenceAnalyzer.h"
#include "kinetic/shadow/ShadowOrderBook.h"
#include "kinetic/signal/PressureSignal.h"
#include "kinetic/signal/SignalDeploymentGate.h"
#include "kinetic/signal/SignalPublication.h"
#include "kinetic/signal/SignalPublicationQueue.h"
#include "kinetic/snapshot/SnapshotBuffer.h"
#include "kinetic/sph/DensityEngine.h"
#include "kinetic/sph/DensityParityGate.h"
#include "kinetic/sph/VectorizedDensityEngine.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace kinetic::pipeline {

enum class ProcessStatus : std::uint8_t {
  Applied = 0,
  Duplicate = 1,
  Gap = 2,
  Reorder = 3,
  SessionChanged = 4,
  InvalidRecord = 5,
  ResyncRequired = 6,
  UnknownOrder = 7,
  Capacity = 8,
  Unsupported = 9,
  Ignored = 10,
  TimeRegression = 11,
  TimestampRequired = 12,
};

struct ProcessResult final {
  ProcessStatus status{ProcessStatus::InvalidRecord};
  std::uint64_t sequence{};
  std::uint64_t missing_first{};
  std::uint64_t missing_last{};
  std::uint64_t quantity_before{};
  std::uint64_t quantity_after{};
};

enum class DensityMode : std::uint8_t {
  LegacyReference = 0,
  ConservativeReference = 1,
  ConservativePrepared = 2,
};

enum class PipelineDensityStatus : std::uint8_t {
  Applied = 0,
  InvalidConfiguration = 1,
  PreparationRejected = 2,
  EvaluationRejected = 3,
  MassBudgetExceeded = 4,
  ResyncRequired = 5,
  OracleRejected = 6,
  ParityBudgetExceeded = 7,
  NoActivePlan = 8,
};

enum class DensityOraclePolicy : std::uint8_t {
  Disabled = 0,
  Observe = 1,
  Enforce = 2,
};

struct DensityPipelineConfig final {
  DensityMode mode{DensityMode::ConservativePrepared};
  sph::DensityBoundaryPolicy boundary_policy{
      sph::DensityBoundaryPolicy::RenormalizeSource};
  float smoothing_length_ticks{4.0F};
  float tick_spacing{1.0F};
  bool normalize_discrete{true};
  double absolute_mass_tolerance{1.0e-3};
  double relative_mass_tolerance{1.0e-6};
  DensityOraclePolicy oracle_policy{DensityOraclePolicy::Disabled};
  std::uint64_t oracle_sample_interval{1U};
  sph::DensityParityBudget parity_budget{};
};

enum class DensityPlanStatus : std::uint8_t {
  Valid = 0,
  InvalidConfiguration = 1,
  InvalidGeneration = 2,
  InvalidStencil = 3,
};

class DensityExecutionPlan final {
public:
  [[nodiscard]] bool valid() const noexcept {
    return status_ == DensityPlanStatus::Valid;
  }

  [[nodiscard]] const DensityPipelineConfig &config() const noexcept {
    return config_;
  }
  [[nodiscard]] const sph::WendlandC2Stencil &stencil() const noexcept {
    return stencil_;
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] DensityPlanStatus status() const noexcept { return status_; }

private:
  template <std::size_t> friend class KineticPipeline;

  DensityPipelineConfig config_{};
  sph::WendlandC2Stencil stencil_{};
  std::uint64_t generation_{};
  DensityPlanStatus status_{DensityPlanStatus::InvalidConfiguration};
};

enum class DensityPlanActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  StaleGeneration = 2,
  TimeRegression = 3,
};

struct DensityPlanActivationResult final {
  DensityPlanActivationStatus status{DensityPlanActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == DensityPlanActivationStatus::Activated;
  }
};

struct PipelineDensityResult final {
  PipelineDensityStatus status{PipelineDensityStatus::InvalidConfiguration};
  sph::DensityBackend backend{sph::DensityBackend::ScalarFallback};
  sph::KernelStencilStatus stencil_status{
      sph::KernelStencilStatus::InvalidSmoothingLength};
  sph::DensityPreparationResult preparation{};
  sph::DensityEvaluationResult evaluation{};
  sph::DensityEvaluationResult oracle_evaluation{};
  sph::DensityParityResult parity{};
  std::uint64_t plan_generation{};
  std::uint64_t oracle_sample_ordinal{};
  bool oracle_executed{false};
  bool oracle_sample_eligible{false};
  bool oracle_sample_skipped{false};
  bool preparation_cache_hit{false};
  bool preparation_cache_eligible{false};
  bool preparation_executed{false};

  [[nodiscard]] bool applied() const noexcept {
    return status == PipelineDensityStatus::Applied;
  }
};

enum class ScheduledDensityStatus : std::uint8_t {
  Applied = 0,
  NotDue = 1,
  EvaluationRejected = 2,
  AcknowledgementRejected = 3,
};

struct ScheduledDensityResult final {
  ScheduledDensityStatus status{ScheduledDensityStatus::NotDue};
  DensityScheduleDecision decision{};
  PipelineDensityResult evaluation{};

  [[nodiscard]] bool applied() const noexcept {
    return status == ScheduledDensityStatus::Applied;
  }
};

enum class PdePlanActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  StaleGeneration = 2,
  IncompatibleSolver = 3,
  InvalidAcceptanceBudget = 4,
  InvalidSubstepConfiguration = 5,
};

struct PdePlanActivationResult final {
  PdePlanActivationStatus status{PdePlanActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == PdePlanActivationStatus::Activated;
  }
};

enum class PipelinePdeStatus : std::uint8_t {
  Applied = 0,
  ResyncRequired = 1,
  NoActivePlan = 2,
  ForcingRejected = 3,
  StepRejected = 4,
  AcceptanceRejected = 5,
};

struct PipelinePdeResult final {
  PipelinePdeStatus status{PipelinePdeStatus::NoActivePlan};
  pde::PdeForcingResult forcing{};
  pde::StepResult step{};
  pde::PdeAcceptanceResult acceptance{};
  std::uint64_t plan_generation{};

  [[nodiscard]] bool applied() const noexcept {
    return status == PipelinePdeStatus::Applied;
  }
};

struct PdeRuntimeCounters final {
  std::uint64_t plan_activation_attempts{};
  std::uint64_t plan_activations{};
  std::uint64_t invalid_plan_activations{};
  std::uint64_t stale_plan_activations{};
  std::uint64_t incompatible_solver_activations{};
  std::uint64_t invalid_acceptance_budget_activations{};
  std::uint64_t invalid_substep_config_activations{};
  std::uint64_t advance_attempts{};
  std::uint64_t advances_applied{};
  std::uint64_t resync_rejections{};
  std::uint64_t no_active_plan{};
  std::uint64_t forcing_rejections{};
  std::uint64_t step_rejections{};
  std::uint64_t acceptance_rejections{};
  std::uint64_t cfl_budget_rejections{};
  std::uint64_t truncation_budget_rejections{};
  std::uint64_t correction_cell_budget_rejections{};
  std::uint64_t mass_balance_budget_rejections{};
  std::uint64_t non_finite_acceptance_rejections{};
  std::uint64_t bounded_advance_attempts{};
  std::uint64_t bounded_advances_applied{};
  std::uint64_t bounded_advance_rejections{};
  std::uint64_t bounded_substeps_completed{};
  std::uint64_t bounded_substep_limit_rejections{};
  std::uint64_t bounded_forcing_rejections{};
  std::uint64_t bounded_solver_rejections{};
  std::uint64_t bounded_acceptance_rejections{};
  std::uint64_t bounded_resync_rejections{};
  std::uint64_t bounded_no_active_plan{};
  std::uint64_t velocity_limited_cells{};
  std::uint64_t source_limited_cells{};
};

struct PdeRuntimeTelemetry final {
  PdeRuntimeCounters counters{};
  PipelinePdeResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
  pde::BoundedPdeStepResult last_bounded_result{};
  std::uint64_t last_bounded_result_sequence{};
  bool has_last_bounded_result{false};
};

struct DensityRuntimeCounters final {
  std::uint64_t attempts{};
  std::uint64_t applied{};
  std::uint64_t invalid_configuration{};
  std::uint64_t preparation_rejected{};
  std::uint64_t evaluation_rejected{};
  std::uint64_t mass_budget_exceeded{};
  std::uint64_t resync_required{};
  std::uint64_t oracle_rejected{};
  std::uint64_t parity_budget_exceeded{};
  std::uint64_t no_active_plan{};
  std::uint64_t oracle_executions{};
  std::uint64_t oracle_observations{};
  std::uint64_t oracle_enforcements{};
  std::uint64_t oracle_parity_failures{};
  std::uint64_t oracle_sampling_candidates{};
  std::uint64_t oracle_samples_skipped{};
  std::uint64_t active_sources_evaluated{};
  std::uint64_t boundary_corrections{};
  std::uint64_t plan_activation_attempts{};
  std::uint64_t plan_activations{};
  std::uint64_t invalid_plan_activations{};
  std::uint64_t stale_plan_activations{};
  std::uint64_t active_plan_evaluations{};
  std::uint64_t preparation_cache_hits{};
  std::uint64_t preparation_cache_misses{};
  std::uint64_t preparation_cache_bypasses{};
  std::uint64_t scheduler_observed_mutations{};
  std::uint64_t scheduler_checks{};
  std::uint64_t scheduler_due{};
  std::uint64_t scheduler_not_due{};
  std::uint64_t scheduler_evaluations_applied{};
  std::uint64_t scheduler_evaluations_rejected{};
  std::uint64_t scheduler_acknowledgements_rejected{};
  std::uint64_t scheduler_time_regressions{};
};

struct DensityRuntimeTelemetry final {
  DensityRuntimeCounters counters{};
  PipelineDensityResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
};

struct FeatureRuntimeCounters final {
  std::uint64_t plan_activation_attempts{};
  std::uint64_t plan_activations{};
  std::uint64_t invalid_plan_activations{};
  std::uint64_t stale_plan_activations{};
  std::uint64_t plan_time_regressions{};
  std::uint64_t multi_plan_activation_attempts{};
  std::uint64_t multi_plan_activations{};
  std::uint64_t qualification_attempts{};
  std::uint64_t qualifications_accepted{};
  std::uint64_t qualifications_rejected{};
  std::uint64_t timed_event_checks{};
  std::uint64_t event_time_regressions{};
  std::uint64_t untimed_event_rejections{};
  std::uint64_t idle_decay_checks{};
  std::uint64_t idle_decay_rejections{};
  std::uint64_t snapshot_restore_attempts{};
  std::uint64_t snapshot_restores{};
  std::uint64_t snapshot_restore_rejections{};
  std::uint64_t snapshot_time_regressions{};
};

struct FeatureRuntimeTelemetry final {
  FeatureRuntimeCounters counters{};
};

struct QualifiedOfiActivationResult final {
  features::OfiDeploymentResult deployment{};
  features::MultiHorizonOfiActivationResult activation{};

  [[nodiscard]] bool activated() const noexcept {
    return deployment.accepted() && activation.activated();
  }
};

enum class PressurePlanActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  NoQualifiedOfi = 2,
  OfiGenerationMismatch = 3,
  StaleGeneration = 4,
};

struct PressurePlanActivationResult final {
  PressurePlanActivationStatus status{
      PressurePlanActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == PressurePlanActivationStatus::Activated;
  }
};

struct QualifiedPressureActivationResult final {
  features::PressureDeploymentResult deployment{};
  PressurePlanActivationResult activation{};

  [[nodiscard]] bool activated() const noexcept {
    return deployment.accepted() && activation.activated();
  }
};

enum class PipelinePressureStatus : std::uint8_t {
  Applied = 0,
  NoActivePlan = 1,
  ResyncRequired = 2,
  ProjectionRejected = 3,
  DeploymentNotReady = 4,
};

struct PipelinePressureResult final {
  PipelinePressureStatus status{PipelinePressureStatus::NoActivePlan};
  features::MultiHorizonPressureResult projection{};
  std::uint64_t plan_generation{};

  [[nodiscard]] bool applied() const noexcept {
    return status == PipelinePressureStatus::Applied;
  }
};

struct PressureRuntimeCounters final {
  std::uint64_t plan_activation_attempts{};
  std::uint64_t plan_activations{};
  std::uint64_t invalid_plan_activations{};
  std::uint64_t no_qualified_ofi_activations{};
  std::uint64_t ofi_generation_activation_mismatches{};
  std::uint64_t stale_plan_activations{};
  std::uint64_t plan_revocations{};
  std::uint64_t qualification_attempts{};
  std::uint64_t qualifications_accepted{};
  std::uint64_t qualifications_rejected{};
  std::uint64_t evaluation_attempts{};
  std::uint64_t evaluations_applied{};
  std::uint64_t no_active_plan{};
  std::uint64_t resync_rejections{};
  std::uint64_t deployment_not_ready_rejections{};
  std::uint64_t projection_rejections{};
  std::uint64_t invalid_feature_rejections{};
  std::uint64_t downstream_not_ready_rejections{};
  std::uint64_t ofi_generation_rejections{};
  std::uint64_t ofi_mode_rejections{};
  std::uint64_t horizon_count_rejections{};
  std::uint64_t non_finite_rejections{};
};

struct PressureRuntimeTelemetry final {
  PressureRuntimeCounters counters{};
  PipelinePressureResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
};

enum class PressureSignalPlanActivationStatus : std::uint8_t {
  Activated = 0,
  InvalidPlan = 1,
  NoQualifiedPressure = 2,
  PressureGenerationMismatch = 3,
  StaleGeneration = 4,
};

struct PressureSignalPlanActivationResult final {
  PressureSignalPlanActivationStatus status{
      PressureSignalPlanActivationStatus::InvalidPlan};
  std::uint64_t previous_generation{};
  std::uint64_t requested_generation{};

  [[nodiscard]] bool activated() const noexcept {
    return status == PressureSignalPlanActivationStatus::Activated;
  }
};

struct QualifiedPressureSignalActivationResult final {
  signal::SignalDeploymentResult deployment{};
  PressureSignalPlanActivationResult activation{};

  [[nodiscard]] bool activated() const noexcept {
    return deployment.accepted() && activation.activated();
  }
};

enum class PipelinePressureSignalStatus : std::uint8_t {
  Applied = 0,
  NoActivePlan = 1,
  UpstreamPressureRejected = 2,
  SignalRejected = 3,
  DeploymentNotReady = 4,
};

struct PipelinePressureSignalResult final {
  PipelinePressureSignalStatus status{
      PipelinePressureSignalStatus::NoActivePlan};
  PipelinePressureResult pressure{};
  signal::PressureSignalResult signal{};

  [[nodiscard]] bool applied() const noexcept {
    return status == PipelinePressureSignalStatus::Applied;
  }
};

struct PressureSignalRuntimeCounters final {
  std::uint64_t plan_activation_attempts{};
  std::uint64_t plan_activations{};
  std::uint64_t invalid_plan_activations{};
  std::uint64_t no_qualified_pressure_activations{};
  std::uint64_t pressure_generation_activation_mismatches{};
  std::uint64_t stale_plan_activations{};
  std::uint64_t plan_revocations{};
  std::uint64_t state_resets{};
  std::uint64_t qualification_attempts{};
  std::uint64_t qualifications_accepted{};
  std::uint64_t qualifications_rejected{};
  std::uint64_t evaluation_attempts{};
  std::uint64_t evaluations_applied{};
  std::uint64_t no_active_plan{};
  std::uint64_t upstream_pressure_rejections{};
  std::uint64_t signal_rejections{};
  std::uint64_t deployment_not_ready_rejections{};
  std::uint64_t invalid_projection_rejections{};
  std::uint64_t downstream_not_ready_rejections{};
  std::uint64_t generation_mismatch_rejections{};
  std::uint64_t resync_rejections{};
  std::uint64_t invalid_sequence_rejections{};
  std::uint64_t sequence_regression_rejections{};
  std::uint64_t non_finite_rejections{};
};

struct PressureSignalRuntimeTelemetry final {
  PressureSignalRuntimeCounters counters{};
  PipelinePressureSignalResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
};

enum class PipelineSignalPublicationStatus : std::uint8_t {
  Published = 0,
  SignalRejected = 1,
  PublicationRejected = 2,
};

struct PipelineSignalPublicationResult final {
  PipelineSignalPublicationStatus status{
      PipelineSignalPublicationStatus::PublicationRejected};
  PipelinePressureSignalResult signal{};
  signal::SignalPublicationResult publication{};

  [[nodiscard]] bool published() const noexcept {
    return status == PipelineSignalPublicationStatus::Published;
  }
};

struct SignalPublicationRuntimeCounters final {
  std::uint64_t attempts{};
  std::uint64_t published{};
  std::uint64_t signal_rejections{};
  std::uint64_t publication_rejections{};
  std::uint64_t not_ready_rejections{};
  std::uint64_t invalid_input_rejections{};
  std::uint64_t generation_mismatch_rejections{};
  std::uint64_t sequence_regression_rejections{};
  std::uint64_t time_regression_rejections{};
  std::uint64_t non_finite_rejections{};
  std::uint64_t sequence_exhausted_rejections{};
};

struct SignalPublicationRuntimeTelemetry final {
  SignalPublicationRuntimeCounters counters{};
  PipelineSignalPublicationResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
};

enum class PipelineSignalDeliveryStatus : std::uint8_t {
  Enqueued = 0,
  SinkBackpressure = 1,
  SinkFaulted = 2,
  PublicationRejected = 3,
  EnqueueRejected = 4,
};

struct PipelineSignalDeliveryResult final {
  PipelineSignalDeliveryStatus status{
      PipelineSignalDeliveryStatus::PublicationRejected};
  PipelineSignalPublicationResult publication{};
  signal::SignalQueueStatus queue_status{signal::SignalQueueStatus::Empty};

  [[nodiscard]] bool enqueued() const noexcept {
    return status == PipelineSignalDeliveryStatus::Enqueued;
  }
};

struct SignalDeliveryRuntimeCounters final {
  std::uint64_t attempts{};
  std::uint64_t enqueued{};
  std::uint64_t sink_backpressure{};
  std::uint64_t sink_faulted{};
  std::uint64_t publication_rejections{};
  std::uint64_t enqueue_rejections{};
};

struct SignalDeliveryRuntimeTelemetry final {
  SignalDeliveryRuntimeCounters counters{};
  PipelineSignalDeliveryResult last_result{};
  std::uint64_t last_result_sequence{};
  bool has_last_result{false};
};

template <std::size_t OrderCapacity> class KineticPipeline final {
public:
  explicit KineticPipeline(pde::PdeParameters parameters) noexcept
      : pde_solver_(parameters),
        density_scheduler_(DensityEvaluationSchedule{}) {}

  KineticPipeline(pde::PdeParameters parameters,
                  const DensityEvaluationSchedule &density_schedule) noexcept
      : pde_solver_(parameters), density_scheduler_(density_schedule) {}

  [[nodiscard]] ProcessResult
  processEvent(const std::uint64_t session_id,
               const contract::CanonicalRecord &record) noexcept {
    return processEventImpl(session_id, record, false, 0U);
  }

  [[nodiscard]] ProcessResult
  processEvent(const std::uint64_t session_id,
               const contract::CanonicalRecord &record,
               const std::uint64_t now_ns) noexcept {
    return processEventImpl(session_id, record, true, now_ns);
  }

  void seedAfterSnapshot(const std::uint64_t session_id,
                         const std::uint64_t snapshot_sequence) noexcept {
    sequence_.seed(session_id, snapshot_sequence + 1U);
    resync_required_ = false;
  }

  // Restore all state that is needed for a contiguous post-snapshot replay.
  // The add_records span is the order-level portion of the snapshot. The
  // operation is transactional: live state is changed only after every
  // record and every rho cell have been accepted.
  [[nodiscard]] bool restoreFromSnapshot(
      const snapshot::SnapshotData &snapshot,
      const std::span<const contract::CanonicalRecord> add_records) noexcept {
    return restoreFromSnapshotImpl(snapshot, add_records, false, 0U);
  }

  [[nodiscard]] bool restoreFromSnapshot(
      const snapshot::SnapshotData &snapshot,
      const std::span<const contract::CanonicalRecord> add_records,
      const std::uint64_t now_ns) noexcept {
    return restoreFromSnapshotImpl(snapshot, add_records, true, now_ns);
  }

  [[nodiscard]] bool resyncRequired() const noexcept {
    return resync_required_;
  }
  [[nodiscard]] const shadow::ShadowOrderBook<OrderCapacity> &
  shadow() const noexcept {
    return shadow_;
  }
  [[nodiscard]] const grid::CircularGrid &grid() const noexcept {
    return grid_;
  }
  [[nodiscard]] const sph::DensityField &density() const noexcept {
    return density_;
  }
  [[nodiscard]] const pde::PdeState &pdeState() const noexcept {
    return pde_state_;
  }
  [[nodiscard]] features::FeatureSnapshot features() const noexcept {
    return features_.snapshot();
  }
  [[nodiscard]] features::FeatureSnapshot
  features(const std::uint64_t now_ns) noexcept {
    saturatingIncrement(feature_telemetry_.counters.idle_decay_checks);
    const features::FeatureSnapshot result = features_.snapshot(now_ns);
    if (!result.valid) {
      saturatingIncrement(feature_telemetry_.counters.idle_decay_rejections);
    }
    return result;
  }
  [[nodiscard]] const pde::MassLedger<pde::kWidth> &ledger() const noexcept {
    return ledger_;
  }
  [[nodiscard]] const pde::PdeForcing &pdeForcing() const noexcept {
    return pde_forcing_;
  }
  [[nodiscard]] const PdeRuntimeTelemetry &pdeTelemetry() const noexcept {
    return pde_telemetry_;
  }
  [[nodiscard]] const DensityRuntimeTelemetry &
  densityTelemetry() const noexcept {
    return density_telemetry_;
  }
  [[nodiscard]] const FeatureRuntimeTelemetry &
  featureTelemetry() const noexcept {
    return feature_telemetry_;
  }
  [[nodiscard]] const PressureRuntimeTelemetry &
  pressureTelemetry() const noexcept {
    return pressure_telemetry_;
  }
  [[nodiscard]] const PressureSignalRuntimeTelemetry &
  pressureSignalTelemetry() const noexcept {
    return pressure_signal_telemetry_;
  }
  [[nodiscard]] const SignalPublicationRuntimeTelemetry &
  signalPublicationTelemetry() const noexcept {
    return signal_publication_telemetry_;
  }
  [[nodiscard]] const SignalDeliveryRuntimeTelemetry &
  signalDeliveryTelemetry() const noexcept {
    return signal_delivery_telemetry_;
  }

  [[nodiscard]] static features::DecayedOfiPlan
  buildOfiDecayPlan(const features::DecayedOfiConfig &config,
                    const std::uint64_t generation) noexcept {
    return features::DecayedOfiAccumulator::buildPlan(config, generation);
  }

  [[nodiscard]] static features::MultiHorizonOfiPlan
  buildMultiHorizonOfiPlan(const features::MultiHorizonOfiConfig &config,
                           const std::uint64_t generation) noexcept {
    return features::MultiHorizonOfiAccumulator::buildPlan(config, generation);
  }

  [[nodiscard]] static features::MultiHorizonPressurePlan
  buildMultiHorizonPressurePlan(
      const features::MultiHorizonPressureConfig &config,
      const std::uint64_t generation,
      const std::uint64_t expected_ofi_generation) noexcept {
    return features::MultiHorizonPressureModel::buildPlan(
        config, generation, expected_ofi_generation);
  }

  [[nodiscard]] static signal::PressureSignalPlan buildPressureSignalPlan(
      const signal::PressureSignalConfig &config,
      const std::uint64_t generation,
      const std::uint64_t expected_pressure_generation) noexcept {
    return signal::PressureSignalModel::buildPlan(config, generation,
                                                  expected_pressure_generation);
  }

  [[nodiscard]] features::DecayedOfiActivationResult
  activateOfiDecayPlan(const features::DecayedOfiPlan &plan,
                       const std::uint64_t now_ns) noexcept {
    saturatingIncrement(feature_telemetry_.counters.plan_activation_attempts);
    if (!density_scheduler_.canAcceptTimestamp(now_ns)) {
      saturatingIncrement(feature_telemetry_.counters.plan_time_regressions);
      features::DecayedOfiActivationResult rejected{};
      rejected.status = features::DecayedOfiActivationStatus::TimeRegression;
      rejected.previous_generation = activeOfiPlanGeneration();
      rejected.requested_generation = plan.generation();
      return rejected;
    }
    const features::DecayedOfiActivationResult result =
        features_.activateOfiDecayPlan(plan, now_ns);
    switch (result.status) {
    case features::DecayedOfiActivationStatus::Activated:
      saturatingIncrement(feature_telemetry_.counters.plan_activations);
      revokePressurePlan();
      multi_horizon_downstream_ready_ = false;
      qualified_ofi_generation_ = 0U;
      (void)density_scheduler_.acceptTimestamp(now_ns);
      break;
    case features::DecayedOfiActivationStatus::InvalidPlan:
      saturatingIncrement(feature_telemetry_.counters.invalid_plan_activations);
      break;
    case features::DecayedOfiActivationStatus::StaleGeneration:
      saturatingIncrement(feature_telemetry_.counters.stale_plan_activations);
      break;
    case features::DecayedOfiActivationStatus::TimeRegression:
      saturatingIncrement(feature_telemetry_.counters.plan_time_regressions);
      break;
    }
    return result;
  }

  [[nodiscard]] features::MultiHorizonOfiActivationResult
  activateMultiHorizonOfiPlan(const features::MultiHorizonOfiPlan &plan,
                              const std::uint64_t now_ns) noexcept {
    saturatingIncrement(feature_telemetry_.counters.plan_activation_attempts);
    saturatingIncrement(
        feature_telemetry_.counters.multi_plan_activation_attempts);
    if (!density_scheduler_.canAcceptTimestamp(now_ns)) {
      saturatingIncrement(feature_telemetry_.counters.plan_time_regressions);
      features::MultiHorizonOfiActivationResult rejected{};
      rejected.status =
          features::MultiHorizonOfiActivationStatus::TimeRegression;
      rejected.previous_generation = activeOfiPlanGeneration();
      rejected.requested_generation = plan.generation();
      return rejected;
    }
    const features::MultiHorizonOfiActivationResult result =
        features_.activateMultiHorizonOfiPlan(plan, now_ns);
    switch (result.status) {
    case features::MultiHorizonOfiActivationStatus::Activated:
      saturatingIncrement(feature_telemetry_.counters.plan_activations);
      saturatingIncrement(feature_telemetry_.counters.multi_plan_activations);
      revokePressurePlan();
      multi_horizon_downstream_ready_ = false;
      qualified_ofi_generation_ = 0U;
      (void)density_scheduler_.acceptTimestamp(now_ns);
      break;
    case features::MultiHorizonOfiActivationStatus::InvalidPlan:
      saturatingIncrement(feature_telemetry_.counters.invalid_plan_activations);
      break;
    case features::MultiHorizonOfiActivationStatus::StaleGeneration:
      saturatingIncrement(feature_telemetry_.counters.stale_plan_activations);
      break;
    case features::MultiHorizonOfiActivationStatus::TimeRegression:
      saturatingIncrement(feature_telemetry_.counters.plan_time_regressions);
      break;
    }
    return result;
  }

  [[nodiscard]] QualifiedOfiActivationResult
  activateQualifiedMultiHorizonOfiPlan(
      const features::MultiHorizonOfiPlan &plan,
      const features::OfiDeploymentBudget &budget,
      const features::OfiDeploymentEvidence &evidence,
      const std::uint64_t now_ns) noexcept {
    QualifiedOfiActivationResult result{};
    saturatingIncrement(feature_telemetry_.counters.qualification_attempts);
    result.deployment =
        features::OfiDeploymentGate::evaluate(plan, budget, evidence);
    if (!result.deployment.accepted()) {
      saturatingIncrement(feature_telemetry_.counters.qualifications_rejected);
      return result;
    }
    result.activation = activateMultiHorizonOfiPlan(plan, now_ns);
    if (!result.activation.activated()) {
      saturatingIncrement(feature_telemetry_.counters.qualifications_rejected);
      return result;
    }
    multi_horizon_downstream_ready_ = true;
    qualified_ofi_generation_ = plan.generation();
    saturatingIncrement(feature_telemetry_.counters.qualifications_accepted);
    return result;
  }

  [[nodiscard]] std::uint64_t activeOfiPlanGeneration() const noexcept {
    return features_.activeOfiPlanGeneration();
  }

  [[nodiscard]] bool multiHorizonDownstreamReady() const noexcept {
    return multi_horizon_downstream_ready_ &&
           features_.ofiMode() == features::OfiMode::StationaryMulti &&
           qualified_ofi_generation_ == activeOfiPlanGeneration();
  }

  [[nodiscard]] std::uint64_t qualifiedOfiGeneration() const noexcept {
    return multiHorizonDownstreamReady() ? qualified_ofi_generation_ : 0U;
  }

  [[nodiscard]] PressurePlanActivationResult activateMultiHorizonPressurePlan(
      const features::MultiHorizonPressurePlan &plan) noexcept {
    PressurePlanActivationResult result{};
    result.previous_generation = last_pressure_plan_generation_;
    result.requested_generation = plan.generation();
    PressureRuntimeCounters &counters = pressure_telemetry_.counters;
    saturatingIncrement(counters.plan_activation_attempts);
    if (!plan.valid()) {
      saturatingIncrement(counters.invalid_plan_activations);
      return result;
    }
    if (!multiHorizonDownstreamReady()) {
      result.status = PressurePlanActivationStatus::NoQualifiedOfi;
      saturatingIncrement(counters.no_qualified_ofi_activations);
      return result;
    }
    if (plan.expectedOfiGeneration() != qualifiedOfiGeneration()) {
      result.status = PressurePlanActivationStatus::OfiGenerationMismatch;
      saturatingIncrement(counters.ofi_generation_activation_mismatches);
      return result;
    }
    if (plan.generation() <= last_pressure_plan_generation_) {
      result.status = PressurePlanActivationStatus::StaleGeneration;
      saturatingIncrement(counters.stale_plan_activations);
      return result;
    }
    active_pressure_plan_ = plan;
    revokePressureSignalPlan();
    last_pressure_plan_generation_ = plan.generation();
    has_active_pressure_plan_ = true;
    pressure_downstream_ready_ = false;
    qualified_pressure_generation_ = 0U;
    result.status = PressurePlanActivationStatus::Activated;
    saturatingIncrement(counters.plan_activations);
    return result;
  }

  [[nodiscard]] QualifiedPressureActivationResult
  activateQualifiedMultiHorizonPressurePlan(
      const features::MultiHorizonPressurePlan &plan,
      const features::PressureDeploymentBudget &budget,
      const features::PressureDeploymentEvidence &evidence) noexcept {
    QualifiedPressureActivationResult result{};
    PressureRuntimeCounters &counters = pressure_telemetry_.counters;
    saturatingIncrement(counters.qualification_attempts);
    result.deployment =
        features::PressureDeploymentGate::evaluate(plan, budget, evidence);
    if (!result.deployment.accepted()) {
      saturatingIncrement(counters.qualifications_rejected);
      return result;
    }
    result.activation = activateMultiHorizonPressurePlan(plan);
    if (!result.activation.activated()) {
      saturatingIncrement(counters.qualifications_rejected);
      return result;
    }
    pressure_downstream_ready_ = true;
    qualified_pressure_generation_ = plan.generation();
    saturatingIncrement(counters.qualifications_accepted);
    return result;
  }

  [[nodiscard]] PipelinePressureResult evaluateMultiHorizonPressure() noexcept {
    PipelinePressureResult result{};
    if (!has_active_pressure_plan_) {
      return recordPressureResult(result);
    }
    result.plan_generation = active_pressure_plan_.generation();
    if (resync_required_) {
      result.status = PipelinePressureStatus::ResyncRequired;
      return recordPressureResult(result);
    }
    result.projection = features::MultiHorizonPressureModel::evaluate(
        features_.snapshot(), active_pressure_plan_,
        multiHorizonDownstreamReady(), qualifiedOfiGeneration());
    result.status = result.projection.applied()
                        ? PipelinePressureStatus::Applied
                        : PipelinePressureStatus::ProjectionRejected;
    return recordPressureResult(result);
  }

  [[nodiscard]] PipelinePressureResult
  evaluateQualifiedMultiHorizonPressure() noexcept {
    if (!pressureDownstreamReady()) {
      PipelinePressureResult result{};
      result.status = PipelinePressureStatus::DeploymentNotReady;
      result.plan_generation = activePressurePlanGeneration();
      return recordPressureResult(result);
    }
    return evaluateMultiHorizonPressure();
  }

  [[nodiscard]] std::uint64_t activePressurePlanGeneration() const noexcept {
    return has_active_pressure_plan_ ? active_pressure_plan_.generation() : 0U;
  }

  [[nodiscard]] bool pressureDownstreamReady() const noexcept {
    return pressure_downstream_ready_ && has_active_pressure_plan_ &&
           multiHorizonDownstreamReady() &&
           qualified_pressure_generation_ == activePressurePlanGeneration() &&
           active_pressure_plan_.expectedOfiGeneration() ==
               qualifiedOfiGeneration();
  }

  [[nodiscard]] std::uint64_t qualifiedPressureGeneration() const noexcept {
    return pressureDownstreamReady() ? qualified_pressure_generation_ : 0U;
  }

  [[nodiscard]] PressureSignalPlanActivationResult
  activatePressureSignalPlan(const signal::PressureSignalPlan &plan) noexcept {
    PressureSignalPlanActivationResult result{};
    result.previous_generation = last_pressure_signal_plan_generation_;
    result.requested_generation = plan.generation();
    PressureSignalRuntimeCounters &counters =
        pressure_signal_telemetry_.counters;
    saturatingIncrement(counters.plan_activation_attempts);
    if (!plan.valid()) {
      saturatingIncrement(counters.invalid_plan_activations);
      return result;
    }
    if (!pressureDownstreamReady()) {
      result.status = PressureSignalPlanActivationStatus::NoQualifiedPressure;
      saturatingIncrement(counters.no_qualified_pressure_activations);
      return result;
    }
    if (plan.expectedPressureGeneration() != qualifiedPressureGeneration()) {
      result.status =
          PressureSignalPlanActivationStatus::PressureGenerationMismatch;
      saturatingIncrement(counters.pressure_generation_activation_mismatches);
      return result;
    }
    if (plan.generation() <= last_pressure_signal_plan_generation_) {
      result.status = PressureSignalPlanActivationStatus::StaleGeneration;
      saturatingIncrement(counters.stale_plan_activations);
      return result;
    }
    const signal::PressureSignalActivationResult activation =
        pressure_signal_model_.activate(plan);
    if (!activation.activated()) {
      saturatingIncrement(counters.invalid_plan_activations);
      return result;
    }
    last_pressure_signal_plan_generation_ = plan.generation();
    has_active_pressure_signal_plan_ = true;
    pressure_signal_downstream_ready_ = false;
    qualified_pressure_signal_generation_ = 0U;
    result.status = PressureSignalPlanActivationStatus::Activated;
    saturatingIncrement(counters.plan_activations);
    return result;
  }

  [[nodiscard]] QualifiedPressureSignalActivationResult
  activateQualifiedPressureSignalPlan(
      const signal::PressureSignalPlan &plan,
      const signal::SignalDeploymentBudget &budget,
      const signal::SignalDeploymentEvidence &evidence) noexcept {
    QualifiedPressureSignalActivationResult result{};
    PressureSignalRuntimeCounters &counters =
        pressure_signal_telemetry_.counters;
    saturatingIncrement(counters.qualification_attempts);
    result.deployment =
        signal::SignalDeploymentGate::evaluate(plan, budget, evidence);
    if (!result.deployment.accepted()) {
      saturatingIncrement(counters.qualifications_rejected);
      return result;
    }
    result.activation = activatePressureSignalPlan(plan);
    if (!result.activation.activated()) {
      saturatingIncrement(counters.qualifications_rejected);
      return result;
    }
    pressure_signal_downstream_ready_ = true;
    qualified_pressure_signal_generation_ = plan.generation();
    saturatingIncrement(counters.qualifications_accepted);
    return result;
  }

  [[nodiscard]] PipelinePressureSignalResult evaluatePressureSignal() noexcept {
    PipelinePressureSignalResult result{};
    if (!has_active_pressure_signal_plan_) {
      return recordPressureSignalResult(result);
    }
    result.pressure = evaluateQualifiedMultiHorizonPressure();
    if (!result.pressure.applied()) {
      result.status = PipelinePressureSignalStatus::UpstreamPressureRejected;
      return recordPressureSignalResult(result);
    }
    signal::PressureSignalInput input{};
    input.pressure = result.pressure.projection;
    input.qualified_pressure_generation = qualifiedPressureGeneration();
    input.kinetic_sequence = last_applied_kinetic_sequence_;
    input.pressure_downstream_ready = pressureDownstreamReady();
    input.resync_required = resync_required_;
    result.signal = pressure_signal_model_.observe(input);
    result.status = result.signal.applied()
                        ? PipelinePressureSignalStatus::Applied
                        : PipelinePressureSignalStatus::SignalRejected;
    return recordPressureSignalResult(result);
  }

  [[nodiscard]] PipelinePressureSignalResult
  evaluatePublishablePressureSignal() noexcept {
    if (!pressureSignalDownstreamReady()) {
      PipelinePressureSignalResult result{};
      result.status = PipelinePressureSignalStatus::DeploymentNotReady;
      return recordPressureSignalResult(result);
    }
    return evaluatePressureSignal();
  }

  [[nodiscard]] std::uint64_t
  activePressureSignalPlanGeneration() const noexcept {
    return has_active_pressure_signal_plan_
               ? pressure_signal_model_.activeGeneration()
               : 0U;
  }

  [[nodiscard]] bool pressureSignalDownstreamReady() const noexcept {
    return pressure_signal_downstream_ready_ &&
           has_active_pressure_signal_plan_ && pressureDownstreamReady() &&
           qualified_pressure_signal_generation_ ==
               activePressureSignalPlanGeneration() &&
           pressure_signal_model_.expectedPressureGeneration() ==
               qualifiedPressureGeneration();
  }

  [[nodiscard]] std::uint64_t
  qualifiedPressureSignalGeneration() const noexcept {
    return pressureSignalDownstreamReady()
               ? qualified_pressure_signal_generation_
               : 0U;
  }

  [[nodiscard]] PipelineSignalPublicationResult
  publishPressureSignal(const std::uint64_t evaluation_timestamp_ns) noexcept {
    PipelineSignalPublicationResult result{};
    result.publication.status = signal_publisher_.preflight(
        last_applied_kinetic_sequence_, evaluation_timestamp_ns);
    if (result.publication.status !=
        signal::SignalPublicationStatus::Published) {
      return recordSignalPublicationResult(result);
    }

    result.signal = evaluatePublishablePressureSignal();
    if (!result.signal.applied()) {
      result.status = PipelineSignalPublicationStatus::SignalRejected;
      return recordSignalPublicationResult(result);
    }

    signal::SignalPublicationInput input{};
    input.signal = result.signal.signal;
    input.pressure = result.signal.pressure.projection;
    input.qualified_signal_generation = qualifiedPressureSignalGeneration();
    input.qualified_pressure_generation = qualifiedPressureGeneration();
    input.qualified_ofi_generation = qualifiedOfiGeneration();
    input.evaluation_timestamp_ns = evaluation_timestamp_ns;
    input.publishable_ready = pressureSignalDownstreamReady();
    result.publication = signal_publisher_.publish(input);
    result.status = result.publication.published()
                        ? PipelineSignalPublicationStatus::Published
                        : PipelineSignalPublicationStatus::PublicationRejected;
    return recordSignalPublicationResult(result);
  }

  template <std::size_t QueueCapacity>
  [[nodiscard]] PipelineSignalDeliveryResult publishPressureSignalTo(
      signal::BoundedSignalPublicationQueue<QueueCapacity> &queue,
      const std::uint64_t evaluation_timestamp_ns) noexcept {
    PipelineSignalDeliveryResult result{};
    if (queue.faulted()) {
      result.status = PipelineSignalDeliveryStatus::SinkFaulted;
      result.queue_status = signal::SignalQueueStatus::Faulted;
      return recordSignalDeliveryResult(result);
    }
    if (!queue.producerReady()) {
      result.status = PipelineSignalDeliveryStatus::SinkBackpressure;
      result.queue_status = signal::SignalQueueStatus::Full;
      return recordSignalDeliveryResult(result);
    }

    result.publication = publishPressureSignal(evaluation_timestamp_ns);
    if (!result.publication.published()) {
      result.status = PipelineSignalDeliveryStatus::PublicationRejected;
      return recordSignalDeliveryResult(result);
    }

    const signal::SignalQueueResult enqueue =
        queue.tryEnqueue(result.publication.publication.record);
    result.queue_status = enqueue.status;
    result.status = enqueue.enqueued()
                        ? PipelineSignalDeliveryStatus::Enqueued
                        : PipelineSignalDeliveryStatus::EnqueueRejected;
    return recordSignalDeliveryResult(result);
  }

  template <std::size_t QueueCapacity>
  [[nodiscard]] bool recoverSignalDeliveryQueueQuiescent(
      signal::BoundedSignalPublicationQueue<QueueCapacity> &queue) noexcept {
    if (!signal_publisher_.canAdvanceOutputEpoch()) {
      return false;
    }
    const std::uint64_t next_epoch = signal_publisher_.outputEpoch() + 1U;
    if (!queue.recoverQuiescent(signal_publisher_.publicationSequence(),
                                signal_publisher_.lastKineticSequence(),
                                next_epoch)) {
      return false;
    }
    return signal_publisher_.advanceOutputEpochQuiescent();
  }

  void evaluateDensity(const float h) noexcept {
    density_engine_.evaluate(grid_, h, density_);
    pde_state_.rho = density_.rho;
  }

  [[nodiscard]] static DensityExecutionPlan
  buildDensityExecutionPlan(const DensityPipelineConfig &config,
                            const std::uint64_t generation) noexcept {
    DensityExecutionPlan plan{};
    plan.config_ = config;
    plan.generation_ = generation;
    if (!validDensityConfig(config)) {
      return plan;
    }
    if (generation == 0U) {
      plan.status_ = DensityPlanStatus::InvalidGeneration;
      return plan;
    }
    if (config.mode != DensityMode::LegacyReference) {
      plan.stencil_ = sph::buildWendlandC2Stencil(
          {config.smoothing_length_ticks, config.tick_spacing,
           config.normalize_discrete});
      if (!plan.stencil_.valid()) {
        plan.status_ = DensityPlanStatus::InvalidStencil;
        return plan;
      }
    }
    plan.status_ = DensityPlanStatus::Valid;
    return plan;
  }

  [[nodiscard]] PipelineDensityResult
  evaluateDensity(const DensityPipelineConfig &config) noexcept {
    DensityExecutionPlan plan{};
    plan.config_ = config;
    if (validDensityConfig(config)) {
      if (config.mode != DensityMode::LegacyReference) {
        plan.stencil_ = sph::buildWendlandC2Stencil(
            {config.smoothing_length_ticks, config.tick_spacing,
             config.normalize_discrete});
        plan.status_ = plan.stencil_.valid()
                           ? DensityPlanStatus::Valid
                           : DensityPlanStatus::InvalidStencil;
      } else {
        plan.status_ = DensityPlanStatus::Valid;
      }
    }
    return evaluateDensityPlan(plan);
  }

  [[nodiscard]] PipelineDensityResult
  evaluateDensity(const DensityExecutionPlan &plan) noexcept {
    return evaluateDensityPlan(plan);
  }

  [[nodiscard]] DensityPlanActivationResult
  activateDensityExecutionPlan(const DensityExecutionPlan &plan) noexcept {
    DensityPlanActivationResult result{};
    result.previous_generation =
        has_active_density_plan_ ? active_density_plan_.generation() : 0U;
    result.requested_generation = plan.generation();
    saturatingIncrement(density_telemetry_.counters.plan_activation_attempts);
    if (!plan.valid()) {
      saturatingIncrement(density_telemetry_.counters.invalid_plan_activations);
      return result;
    }
    if (has_active_density_plan_ &&
        plan.generation() <= active_density_plan_.generation()) {
      result.status = DensityPlanActivationStatus::StaleGeneration;
      saturatingIncrement(density_telemetry_.counters.stale_plan_activations);
      return result;
    }
    active_density_plan_ = plan;
    has_active_density_plan_ = true;
    result.status = DensityPlanActivationStatus::Activated;
    saturatingIncrement(density_telemetry_.counters.plan_activations);
    return result;
  }

  [[nodiscard]] DensityPlanActivationResult
  activateDensityExecutionPlan(const DensityExecutionPlan &plan,
                               const std::uint64_t now_ns) noexcept {
    const std::uint64_t regressions_before =
        density_scheduler_.timeRegressionCount();
    if (!density_scheduler_.acceptTimestamp(now_ns)) {
      recordSchedulerTimeRegressions(regressions_before);
      saturatingIncrement(density_telemetry_.counters.plan_activation_attempts);
      DensityPlanActivationResult rejected{};
      rejected.status = DensityPlanActivationStatus::TimeRegression;
      rejected.previous_generation = activeDensityPlanGeneration();
      rejected.requested_generation = plan.generation();
      return rejected;
    }
    const DensityPlanActivationResult result =
        activateDensityExecutionPlan(plan);
    if (result.activated()) {
      (void)density_scheduler_.reset(grid_.revision(), now_ns, true);
    }
    return result;
  }

  [[nodiscard]] PipelineDensityResult evaluateActiveDensity() noexcept {
    if (!has_active_density_plan_) {
      PipelineDensityResult result{};
      result.status = PipelineDensityStatus::NoActivePlan;
      return recordDensityResult(result, DensityOraclePolicy::Disabled);
    }
    saturatingIncrement(density_telemetry_.counters.active_plan_evaluations);
    return evaluateDensityPlan(active_density_plan_);
  }

  [[nodiscard]] std::uint64_t activeDensityPlanGeneration() const noexcept {
    return has_active_density_plan_ ? active_density_plan_.generation() : 0U;
  }

  [[nodiscard]] DensityScheduleDecision
  densityScheduleDecision(const std::uint64_t now_ns) noexcept {
    const std::uint64_t regressions_before =
        density_scheduler_.timeRegressionCount();
    const DensityScheduleDecision result = density_scheduler_.decision(now_ns);
    recordSchedulerTimeRegressions(regressions_before);
    return result;
  }

  [[nodiscard]] ScheduledDensityResult
  evaluateDensityIfDue(const std::uint64_t now_ns) noexcept {
    ScheduledDensityResult result{};
    const std::uint64_t regressions_before =
        density_scheduler_.timeRegressionCount();
    result.decision = density_scheduler_.decision(now_ns);
    recordSchedulerTimeRegressions(regressions_before);
    saturatingIncrement(density_telemetry_.counters.scheduler_checks);
    if (!result.decision.due()) {
      saturatingIncrement(density_telemetry_.counters.scheduler_not_due);
      return result;
    }
    saturatingIncrement(density_telemetry_.counters.scheduler_due);
    result.evaluation = evaluateActiveDensity();
    if (!result.evaluation.applied()) {
      result.status = ScheduledDensityStatus::EvaluationRejected;
      saturatingIncrement(
          density_telemetry_.counters.scheduler_evaluations_rejected);
      return result;
    }
    if (!density_scheduler_.markEvaluated(grid_.revision(), now_ns)) {
      result.status = ScheduledDensityStatus::AcknowledgementRejected;
      saturatingIncrement(
          density_telemetry_.counters.scheduler_acknowledgements_rejected);
      return result;
    }
    result.status = ScheduledDensityStatus::Applied;
    saturatingIncrement(
        density_telemetry_.counters.scheduler_evaluations_applied);
    return result;
  }

  [[nodiscard]] pde::StepResult advancePde(const pde::PdeForcing &forcing,
                                           const double dt) noexcept {
    if (resync_required_) {
      return {pde::StepStatus::NonFiniteInput, 0.0, 0.0};
    }
    pde::PdeState next_state{};
    pde::MassLedger<pde::kWidth> next_ledger{};
    next_ledger.begin(pde_state_.rho, pde_solver_.parameters().dx);
    const pde::StepResult result =
        pde_solver_.step(pde_state_, forcing, dt, next_state, next_ledger);
    if (result.status == pde::StepStatus::Applied) {
      pde_state_ = next_state;
      ledger_ = next_ledger;
      pde_forcing_ = forcing;
    }
    return result;
  }

  [[nodiscard]] static pde::PdeForcingExecutionPlan
  buildPdeForcingExecutionPlan(const pde::PdeForcingConfig &config,
                               const std::uint64_t generation) noexcept {
    return pde::PdeForcingModel::buildExecutionPlan(config, generation);
  }

  [[nodiscard]] PdePlanActivationResult activatePdeForcingExecutionPlan(
      const pde::PdeForcingExecutionPlan &plan) noexcept {
    return activatePdeForcingExecutionPlan(plan, pde::PdeAcceptanceBudget{},
                                           pde::PdeSubstepConfig{});
  }

  [[nodiscard]] PdePlanActivationResult activatePdeForcingExecutionPlan(
      const pde::PdeForcingExecutionPlan &plan,
      const pde::PdeAcceptanceBudget &acceptance_budget) noexcept {
    return activatePdeForcingExecutionPlan(plan, acceptance_budget,
                                           pde::PdeSubstepConfig{});
  }

  [[nodiscard]] PdePlanActivationResult activatePdeForcingExecutionPlan(
      const pde::PdeForcingExecutionPlan &plan,
      const pde::PdeAcceptanceBudget &acceptance_budget,
      const pde::PdeSubstepConfig &substep_config) noexcept {
    PdePlanActivationResult result{};
    result.previous_generation = activePdeForcingPlanGeneration();
    result.requested_generation = plan.generation();
    saturatingIncrement(pde_telemetry_.counters.plan_activation_attempts);
    if (!plan.valid()) {
      saturatingIncrement(pde_telemetry_.counters.invalid_plan_activations);
      return result;
    }
    if (!pde::PdeAcceptanceGate::validBudget(acceptance_budget)) {
      result.status = PdePlanActivationStatus::InvalidAcceptanceBudget;
      saturatingIncrement(
          pde_telemetry_.counters.invalid_acceptance_budget_activations);
      return result;
    }
    if (!pde::BoundedPdeStepper::validConfig(substep_config)) {
      result.status = PdePlanActivationStatus::InvalidSubstepConfiguration;
      saturatingIncrement(
          pde_telemetry_.counters.invalid_substep_config_activations);
      return result;
    }
    if (has_active_pde_forcing_plan_ &&
        plan.generation() <= active_pde_forcing_plan_.generation()) {
      result.status = PdePlanActivationStatus::StaleGeneration;
      saturatingIncrement(pde_telemetry_.counters.stale_plan_activations);
      return result;
    }
    if (plan.config().dx_ticks != pde_solver_.parameters().dx) {
      result.status = PdePlanActivationStatus::IncompatibleSolver;
      saturatingIncrement(
          pde_telemetry_.counters.incompatible_solver_activations);
      return result;
    }
    active_pde_forcing_plan_ = plan;
    active_pde_acceptance_budget_ = acceptance_budget;
    active_pde_substep_config_ = substep_config;
    has_active_pde_forcing_plan_ = true;
    result.status = PdePlanActivationStatus::Activated;
    saturatingIncrement(pde_telemetry_.counters.plan_activations);
    return result;
  }

  [[nodiscard]] std::uint64_t activePdeForcingPlanGeneration() const noexcept {
    return has_active_pde_forcing_plan_ ? active_pde_forcing_plan_.generation()
                                        : 0U;
  }

  [[nodiscard]] PipelinePdeResult
  advancePdeWithActivePlan(const double dt) noexcept {
    PipelinePdeResult result{};
    result.plan_generation = activePdeForcingPlanGeneration();
    saturatingIncrement(pde_telemetry_.counters.advance_attempts);
    if (resync_required_) {
      result.status = PipelinePdeStatus::ResyncRequired;
      saturatingIncrement(pde_telemetry_.counters.resync_rejections);
      return recordPdeResult(result);
    }
    if (!has_active_pde_forcing_plan_) {
      saturatingIncrement(pde_telemetry_.counters.no_active_plan);
      return recordPdeResult(result);
    }

    pde::PdeForcing next_forcing{};
    result.forcing = pde_forcing_model_.build(
        pde_state_, features(), active_pde_forcing_plan_, next_forcing);
    if (!result.forcing.applied()) {
      result.status = PipelinePdeStatus::ForcingRejected;
      saturatingIncrement(pde_telemetry_.counters.forcing_rejections);
      return recordPdeResult(result);
    }

    pde::PdeState next_state{};
    pde::MassLedger<pde::kWidth> next_ledger{};
    next_ledger.begin(pde_state_.rho, pde_solver_.parameters().dx);
    result.step =
        pde_solver_.step(pde_state_, next_forcing, dt, next_state, next_ledger);
    if (result.step.status != pde::StepStatus::Applied) {
      result.status = PipelinePdeStatus::StepRejected;
      saturatingIncrement(pde_telemetry_.counters.step_rejections);
      return recordPdeResult(result);
    }

    result.acceptance = pde_acceptance_gate_.evaluate(
        result.step, next_ledger, active_pde_acceptance_budget_);
    if (!result.acceptance.accepted()) {
      result.status = PipelinePdeStatus::AcceptanceRejected;
      recordPdeAcceptanceRejection(result.acceptance.status);
      return recordPdeResult(result);
    }

    pde_state_ = next_state;
    pde_forcing_ = next_forcing;
    ledger_ = next_ledger;
    result.status = PipelinePdeStatus::Applied;
    saturatingIncrement(pde_telemetry_.counters.advances_applied);
    saturatingAdd(pde_telemetry_.counters.velocity_limited_cells,
                  result.forcing.velocity_limited_cells);
    saturatingAdd(pde_telemetry_.counters.source_limited_cells,
                  result.forcing.source_limited_cells);
    return recordPdeResult(result);
  }

  [[nodiscard]] pde::BoundedPdeStepResult
  advancePdeBoundedWithActivePlan(const double dt) noexcept {
    pde::BoundedPdeStepResult result{};
    result.requested_dt = dt;
    saturatingIncrement(pde_telemetry_.counters.bounded_advance_attempts);
    if (resync_required_) {
      result.status = pde::BoundedPdeStepStatus::ResyncRequired;
      saturatingIncrement(pde_telemetry_.counters.bounded_resync_rejections);
      return recordBoundedPdeResult(result);
    }
    if (!has_active_pde_forcing_plan_) {
      result.status = pde::BoundedPdeStepStatus::NoActivePlan;
      saturatingIncrement(pde_telemetry_.counters.bounded_no_active_plan);
      return recordBoundedPdeResult(result);
    }

    pde::PdeState next_state{};
    pde::PdeForcing next_forcing{};
    pde::MassLedger<pde::kWidth> next_ledger{};
    result = pde_bounded_stepper_.advance(
        pde_solver_, pde_forcing_model_, pde_acceptance_gate_,
        active_pde_forcing_plan_, active_pde_acceptance_budget_,
        active_pde_substep_config_, features(), pde_state_, dt, next_state,
        next_forcing, next_ledger);
    if (result.applied()) {
      pde_state_ = next_state;
      pde_forcing_ = next_forcing;
      ledger_ = next_ledger;
      saturatingIncrement(pde_telemetry_.counters.bounded_advances_applied);
    }
    return recordBoundedPdeResult(result);
  }

private:
  [[nodiscard]] ProcessResult processEventImpl(
      const std::uint64_t session_id, const contract::CanonicalRecord &record,
      const bool has_timestamp, const std::uint64_t now_ns) noexcept {
    if (!contract::validate(record)) {
      return {ProcessStatus::InvalidRecord,
              record.kinetic_sequence,
              0U,
              0U,
              0U,
              0U};
    }
    if (!has_timestamp && activeOfiPlanGeneration() != 0U) {
      saturatingIncrement(feature_telemetry_.counters.untimed_event_rejections);
      return {ProcessStatus::TimestampRequired,
              record.kinetic_sequence,
              0U,
              0U,
              0U,
              0U};
    }
    if (has_timestamp) {
      saturatingIncrement(feature_telemetry_.counters.timed_event_checks);
      const bool feature_time_valid = features_.canAcceptTimestamp(now_ns);
      const bool scheduler_time_valid =
          density_scheduler_.canAcceptTimestamp(now_ns);
      if (!feature_time_valid || !scheduler_time_valid) {
        saturatingIncrement(feature_telemetry_.counters.event_time_regressions);
        if (!scheduler_time_valid) {
          const std::uint64_t regressions_before =
              density_scheduler_.timeRegressionCount();
          (void)density_scheduler_.acceptTimestamp(now_ns);
          recordSchedulerTimeRegressions(regressions_before);
        }
        return {ProcessStatus::TimeRegression,
                record.kinetic_sequence,
                0U,
                0U,
                0U,
                0U};
      }
    }

    const sequencing::Observation observation =
        sequence_.observe(session_id, record.kinetic_sequence);
    switch (observation.disposition) {
    case sequencing::Disposition::Duplicate:
      return {
          ProcessStatus::Duplicate, record.kinetic_sequence, 0U, 0U, 0U, 0U};
    case sequencing::Disposition::Gap:
      resync_required_ = true;
      return {ProcessStatus::Gap,
              record.kinetic_sequence,
              observation.missing_first,
              observation.missing_last,
              0U,
              0U};
    case sequencing::Disposition::Reorder:
      resync_required_ = true;
      return {ProcessStatus::Reorder, record.kinetic_sequence, 0U, 0U, 0U, 0U};
    case sequencing::Disposition::SessionChanged:
      resync_required_ = true;
      return {ProcessStatus::SessionChanged,
              record.kinetic_sequence,
              0U,
              0U,
              0U,
              0U};
    case sequencing::Disposition::Invalid:
      return {ProcessStatus::InvalidRecord,
              record.kinetic_sequence,
              0U,
              0U,
              0U,
              0U};
    case sequencing::Disposition::First:
    case sequencing::Disposition::Contiguous:
      break;
    }

    if (resync_required_) {
      return {ProcessStatus::ResyncRequired,
              record.kinetic_sequence,
              0U,
              0U,
              0U,
              0U};
    }

    const shadow::ApplyResult applied = shadow_.apply(record);
    if (applied.status != shadow::ApplyStatus::Applied) {
      return {mapStatus(applied.status), record.kinetic_sequence, 0U, 0U,
              applied.quantity_before,   applied.quantity_after};
    }

    const std::int64_t delta =
        static_cast<std::int64_t>(applied.quantity_after) -
        static_cast<std::int64_t>(applied.quantity_before);
    const bool visible =
        grid_.indexForPrice(record.price_ticks) != grid::kWidth;
    (void)grid_.addMass(record.price_ticks, static_cast<float>(delta));
    const bool feature_applied =
        has_timestamp ? features_.onApplied(record, applied, visible, now_ns)
                      : (features_.onApplied(record, applied, visible), true);
    if (!feature_applied) {
      resync_required_ = true;
      return {ProcessStatus::ResyncRequired, record.kinetic_sequence, 0U, 0U,
              applied.quantity_before,       applied.quantity_after};
    }
    if (has_timestamp) {
      const std::uint64_t regressions_before =
          density_scheduler_.timeRegressionCount();
      if (density_scheduler_.observeAppliedRevision(grid_.revision(), now_ns)) {
        saturatingIncrement(
            density_telemetry_.counters.scheduler_observed_mutations);
      }
      recordSchedulerTimeRegressions(regressions_before);
    }
    last_applied_kinetic_sequence_ = record.kinetic_sequence;
    return {ProcessStatus::Applied,  record.kinetic_sequence, 0U, 0U,
            applied.quantity_before, applied.quantity_after};
  }

  [[nodiscard]] bool restoreFromSnapshotImpl(
      const snapshot::SnapshotData &snapshot,
      const std::span<const contract::CanonicalRecord> add_records,
      const bool has_timestamp, const std::uint64_t now_ns) noexcept {
    saturatingIncrement(feature_telemetry_.counters.snapshot_restore_attempts);
    const auto reject = [this]() noexcept {
      saturatingIncrement(
          feature_telemetry_.counters.snapshot_restore_rejections);
      return false;
    };
    if (!has_timestamp && activeOfiPlanGeneration() != 0U) {
      return reject();
    }
    if (has_timestamp && (!features_.canAcceptTimestamp(now_ns) ||
                          !density_scheduler_.canAcceptTimestamp(now_ns))) {
      saturatingIncrement(
          feature_telemetry_.counters.snapshot_time_regressions);
      if (!density_scheduler_.canAcceptTimestamp(now_ns)) {
        const std::uint64_t regressions_before =
            density_scheduler_.timeRegressionCount();
        (void)density_scheduler_.acceptTimestamp(now_ns);
        recordSchedulerTimeRegressions(regressions_before);
      }
      return reject();
    }
    if (snapshot.session_id == 0U ||
        snapshot.snapshot_sequence == contract::kSequenceNone) {
      return reject();
    }
    for (const float value : snapshot.rho) {
      if (!std::isfinite(value) || value < 0.0F) {
        return reject();
      }
    }

    shadow::ShadowOrderBook<OrderCapacity> next_shadow{};
    grid::CircularGrid next_grid{};
    next_grid.reset(snapshot.origin_tick - grid::kLowerOffset);
    features::FeatureEngine next_features =
        has_timestamp ? features_ : features::FeatureEngine{};
    if (has_timestamp && !next_features.resetState(now_ns)) {
      return reject();
    }
    for (const contract::CanonicalRecord &record : add_records) {
      if (record.event_type != contract::EventType::Add ||
          !contract::validate(record)) {
        return reject();
      }
      const shadow::ApplyResult applied = next_shadow.apply(record);
      if (applied.status != shadow::ApplyStatus::Applied ||
          !next_grid.addMass(record.price_ticks,
                             static_cast<float>(record.size_lots))) {
        return reject();
      }
      const bool visible =
          next_grid.indexForPrice(record.price_ticks) != grid::kWidth;
      if (!next_features.seedDepth(record, applied, visible)) {
        return reject();
      }
    }

    DensityEvaluationScheduler next_scheduler = density_scheduler_;
    if (has_timestamp &&
        !next_scheduler.reset(next_grid.revision(), now_ns, true)) {
      return reject();
    }
    sph::DensityField next_density{};
    next_density.rho = snapshot.rho;
    pde::PdeState next_pde{};
    next_pde.rho = snapshot.rho;

    shadow_ = next_shadow;
    grid_ = next_grid;
    features_ = next_features;
    if (has_timestamp) {
      density_scheduler_ = next_scheduler;
    }
    density_ = next_density;
    pde_state_ = next_pde;
    ledger_ = pde::MassLedger<pde::kWidth>{};
    prepared_density_cache_valid_ = false;
    sequence_.seed(snapshot.session_id, snapshot.snapshot_sequence + 1U);
    last_applied_kinetic_sequence_ = snapshot.snapshot_sequence;
    if (has_active_pressure_signal_plan_) {
      pressure_signal_model_.resetState();
      saturatingIncrement(pressure_signal_telemetry_.counters.state_resets);
    }
    resync_required_ = false;
    saturatingIncrement(feature_telemetry_.counters.snapshot_restores);
    return true;
  }

  [[nodiscard]] pde::BoundedPdeStepResult
  recordBoundedPdeResult(const pde::BoundedPdeStepResult &result) noexcept {
    PdeRuntimeCounters &counters = pde_telemetry_.counters;
    saturatingAdd(counters.bounded_substeps_completed,
                  result.completed_substeps);
    if (!result.applied()) {
      saturatingIncrement(counters.bounded_advance_rejections);
      switch (result.status) {
      case pde::BoundedPdeStepStatus::SubstepLimitExceeded:
        saturatingIncrement(counters.bounded_substep_limit_rejections);
        break;
      case pde::BoundedPdeStepStatus::ForcingRejected:
        saturatingIncrement(counters.bounded_forcing_rejections);
        break;
      case pde::BoundedPdeStepStatus::SolverRejected:
        saturatingIncrement(counters.bounded_solver_rejections);
        break;
      case pde::BoundedPdeStepStatus::SubstepAcceptanceRejected:
      case pde::BoundedPdeStepStatus::AggregateAcceptanceRejected:
        saturatingIncrement(counters.bounded_acceptance_rejections);
        break;
      case pde::BoundedPdeStepStatus::Applied:
      case pde::BoundedPdeStepStatus::InvalidConfiguration:
      case pde::BoundedPdeStepStatus::InvalidInput:
      case pde::BoundedPdeStepStatus::IncompatibleGridSpacing:
      case pde::BoundedPdeStepStatus::ResyncRequired:
      case pde::BoundedPdeStepStatus::NoActivePlan:
        break;
      }
    }
    pde_telemetry_.last_bounded_result = result;
    saturatingIncrement(pde_telemetry_.last_bounded_result_sequence);
    pde_telemetry_.has_last_bounded_result = true;
    return result;
  }

  void
  recordPdeAcceptanceRejection(const pde::PdeAcceptanceStatus status) noexcept {
    PdeRuntimeCounters &counters = pde_telemetry_.counters;
    saturatingIncrement(counters.acceptance_rejections);
    switch (status) {
    case pde::PdeAcceptanceStatus::CflBudgetExceeded:
      saturatingIncrement(counters.cfl_budget_rejections);
      break;
    case pde::PdeAcceptanceStatus::TruncationBudgetExceeded:
      saturatingIncrement(counters.truncation_budget_rejections);
      break;
    case pde::PdeAcceptanceStatus::CorrectionCellBudgetExceeded:
      saturatingIncrement(counters.correction_cell_budget_rejections);
      break;
    case pde::PdeAcceptanceStatus::MassBalanceBudgetExceeded:
      saturatingIncrement(counters.mass_balance_budget_rejections);
      break;
    case pde::PdeAcceptanceStatus::NonFiniteDiagnostics:
      saturatingIncrement(counters.non_finite_acceptance_rejections);
      break;
    case pde::PdeAcceptanceStatus::Accepted:
    case pde::PdeAcceptanceStatus::InvalidBudget:
    case pde::PdeAcceptanceStatus::StepRejected:
      break;
    }
  }

  [[nodiscard]] PipelinePdeResult
  recordPdeResult(const PipelinePdeResult &result) noexcept {
    pde_telemetry_.last_result = result;
    saturatingIncrement(pde_telemetry_.last_result_sequence);
    pde_telemetry_.has_last_result = true;
    return result;
  }

  void revokePressurePlan() noexcept {
    revokePressureSignalPlan();
    if (has_active_pressure_plan_) {
      saturatingIncrement(pressure_telemetry_.counters.plan_revocations);
      has_active_pressure_plan_ = false;
    }
    pressure_downstream_ready_ = false;
    qualified_pressure_generation_ = 0U;
  }

  void revokePressureSignalPlan() noexcept {
    if (has_active_pressure_signal_plan_) {
      saturatingIncrement(pressure_signal_telemetry_.counters.plan_revocations);
      has_active_pressure_signal_plan_ = false;
      pressure_signal_model_.reset();
    }
    pressure_signal_downstream_ready_ = false;
    qualified_pressure_signal_generation_ = 0U;
  }

  [[nodiscard]] PipelinePressureResult
  recordPressureResult(const PipelinePressureResult &result) noexcept {
    PressureRuntimeCounters &counters = pressure_telemetry_.counters;
    saturatingIncrement(counters.evaluation_attempts);
    switch (result.status) {
    case PipelinePressureStatus::Applied:
      saturatingIncrement(counters.evaluations_applied);
      break;
    case PipelinePressureStatus::NoActivePlan:
      saturatingIncrement(counters.no_active_plan);
      break;
    case PipelinePressureStatus::ResyncRequired:
      saturatingIncrement(counters.resync_rejections);
      break;
    case PipelinePressureStatus::DeploymentNotReady:
      saturatingIncrement(counters.deployment_not_ready_rejections);
      break;
    case PipelinePressureStatus::ProjectionRejected:
      saturatingIncrement(counters.projection_rejections);
      switch (result.projection.status) {
      case features::MultiHorizonPressureStatus::InvalidFeatures:
        saturatingIncrement(counters.invalid_feature_rejections);
        break;
      case features::MultiHorizonPressureStatus::DownstreamNotReady:
        saturatingIncrement(counters.downstream_not_ready_rejections);
        break;
      case features::MultiHorizonPressureStatus::OfiGenerationMismatch:
        saturatingIncrement(counters.ofi_generation_rejections);
        break;
      case features::MultiHorizonPressureStatus::InvalidOfiMode:
        saturatingIncrement(counters.ofi_mode_rejections);
        break;
      case features::MultiHorizonPressureStatus::HorizonCountMismatch:
        saturatingIncrement(counters.horizon_count_rejections);
        break;
      case features::MultiHorizonPressureStatus::NonFiniteOutput:
        saturatingIncrement(counters.non_finite_rejections);
        break;
      case features::MultiHorizonPressureStatus::Applied:
      case features::MultiHorizonPressureStatus::InvalidPlan:
        break;
      }
      break;
    }
    pressure_telemetry_.last_result = result;
    saturatingIncrement(pressure_telemetry_.last_result_sequence);
    pressure_telemetry_.has_last_result = true;
    return result;
  }

  [[nodiscard]] PipelinePressureSignalResult recordPressureSignalResult(
      const PipelinePressureSignalResult &result) noexcept {
    PressureSignalRuntimeCounters &counters =
        pressure_signal_telemetry_.counters;
    saturatingIncrement(counters.evaluation_attempts);
    switch (result.status) {
    case PipelinePressureSignalStatus::Applied:
      saturatingIncrement(counters.evaluations_applied);
      break;
    case PipelinePressureSignalStatus::NoActivePlan:
      saturatingIncrement(counters.no_active_plan);
      break;
    case PipelinePressureSignalStatus::UpstreamPressureRejected:
      saturatingIncrement(counters.upstream_pressure_rejections);
      break;
    case PipelinePressureSignalStatus::SignalRejected:
      saturatingIncrement(counters.signal_rejections);
      switch (result.signal.status) {
      case signal::PressureSignalStatus::InvalidProjection:
        saturatingIncrement(counters.invalid_projection_rejections);
        break;
      case signal::PressureSignalStatus::DownstreamNotReady:
        saturatingIncrement(counters.downstream_not_ready_rejections);
        break;
      case signal::PressureSignalStatus::PressureGenerationMismatch:
        saturatingIncrement(counters.generation_mismatch_rejections);
        break;
      case signal::PressureSignalStatus::ResyncRequired:
        saturatingIncrement(counters.resync_rejections);
        break;
      case signal::PressureSignalStatus::InvalidSequence:
        saturatingIncrement(counters.invalid_sequence_rejections);
        break;
      case signal::PressureSignalStatus::SequenceRegression:
        saturatingIncrement(counters.sequence_regression_rejections);
        break;
      case signal::PressureSignalStatus::NonFiniteOutput:
        saturatingIncrement(counters.non_finite_rejections);
        break;
      case signal::PressureSignalStatus::Applied:
      case signal::PressureSignalStatus::NoActivePlan:
        break;
      }
      break;
    case PipelinePressureSignalStatus::DeploymentNotReady:
      saturatingIncrement(counters.deployment_not_ready_rejections);
      break;
    }
    pressure_signal_telemetry_.last_result = result;
    saturatingIncrement(pressure_signal_telemetry_.last_result_sequence);
    pressure_signal_telemetry_.has_last_result = true;
    return result;
  }

  [[nodiscard]] PipelineSignalPublicationResult recordSignalPublicationResult(
      const PipelineSignalPublicationResult &result) noexcept {
    SignalPublicationRuntimeCounters &counters =
        signal_publication_telemetry_.counters;
    saturatingIncrement(counters.attempts);
    switch (result.status) {
    case PipelineSignalPublicationStatus::Published:
      saturatingIncrement(counters.published);
      break;
    case PipelineSignalPublicationStatus::SignalRejected:
      saturatingIncrement(counters.signal_rejections);
      break;
    case PipelineSignalPublicationStatus::PublicationRejected:
      saturatingIncrement(counters.publication_rejections);
      switch (result.publication.status) {
      case signal::SignalPublicationStatus::NotReady:
        saturatingIncrement(counters.not_ready_rejections);
        break;
      case signal::SignalPublicationStatus::InvalidInput:
        saturatingIncrement(counters.invalid_input_rejections);
        break;
      case signal::SignalPublicationStatus::GenerationMismatch:
        saturatingIncrement(counters.generation_mismatch_rejections);
        break;
      case signal::SignalPublicationStatus::SequenceRegression:
        saturatingIncrement(counters.sequence_regression_rejections);
        break;
      case signal::SignalPublicationStatus::TimeRegression:
        saturatingIncrement(counters.time_regression_rejections);
        break;
      case signal::SignalPublicationStatus::NonFiniteValue:
        saturatingIncrement(counters.non_finite_rejections);
        break;
      case signal::SignalPublicationStatus::SequenceExhausted:
        saturatingIncrement(counters.sequence_exhausted_rejections);
        break;
      case signal::SignalPublicationStatus::Published:
        break;
      }
      break;
    }
    signal_publication_telemetry_.last_result = result;
    saturatingIncrement(signal_publication_telemetry_.last_result_sequence);
    signal_publication_telemetry_.has_last_result = true;
    return result;
  }

  [[nodiscard]] PipelineSignalDeliveryResult recordSignalDeliveryResult(
      const PipelineSignalDeliveryResult &result) noexcept {
    SignalDeliveryRuntimeCounters &counters =
        signal_delivery_telemetry_.counters;
    saturatingIncrement(counters.attempts);
    switch (result.status) {
    case PipelineSignalDeliveryStatus::Enqueued:
      saturatingIncrement(counters.enqueued);
      break;
    case PipelineSignalDeliveryStatus::SinkBackpressure:
      saturatingIncrement(counters.sink_backpressure);
      break;
    case PipelineSignalDeliveryStatus::SinkFaulted:
      saturatingIncrement(counters.sink_faulted);
      break;
    case PipelineSignalDeliveryStatus::PublicationRejected:
      saturatingIncrement(counters.publication_rejections);
      break;
    case PipelineSignalDeliveryStatus::EnqueueRejected:
      saturatingIncrement(counters.enqueue_rejections);
      break;
    }
    signal_delivery_telemetry_.last_result = result;
    saturatingIncrement(signal_delivery_telemetry_.last_result_sequence);
    signal_delivery_telemetry_.has_last_result = true;
    return result;
  }

  void
  recordSchedulerTimeRegressions(const std::uint64_t previous_count) noexcept {
    const std::uint64_t current_count =
        density_scheduler_.timeRegressionCount();
    if (current_count > previous_count) {
      saturatingAdd(density_telemetry_.counters.scheduler_time_regressions,
                    current_count - previous_count);
    }
  }

  [[nodiscard]] PipelineDensityResult
  evaluateDensityPlan(const DensityExecutionPlan &plan) noexcept {
    PipelineDensityResult result{};
    result.backend = sph::VectorizedDensityEngine::backend();
    result.plan_generation = plan.generation();
    if (resync_required_) {
      result.status = PipelineDensityStatus::ResyncRequired;
      return recordDensityResult(result, plan.config().oracle_policy);
    }
    if (!plan.valid()) {
      result.stencil_status = plan.stencil().status;
      return recordDensityResult(result, plan.config().oracle_policy);
    }

    const DensityPipelineConfig &config = plan.config();
    if (plan.generation() == 0U &&
        config.oracle_policy == DensityOraclePolicy::Observe &&
        config.oracle_sample_interval != 1U) {
      return recordDensityResult(result, config.oracle_policy);
    }

    if (config.mode == DensityMode::LegacyReference) {
      sph::DensityField candidate{};
      density_engine_.evaluate(grid_, config.smoothing_length_ticks, candidate);
      for (const float value : candidate.rho) {
        if (!std::isfinite(value) || value < 0.0F) {
          result.status = PipelineDensityStatus::EvaluationRejected;
          result.evaluation.status =
              sph::DensityEvaluationStatus::NonFiniteDensity;
          return recordDensityResult(result, config.oracle_policy);
        }
      }
      density_ = candidate;
      pde_state_.rho = candidate.rho;
      result.status = PipelineDensityStatus::Applied;
      result.evaluation.status = sph::DensityEvaluationStatus::Valid;
      return recordDensityResult(result, config.oracle_policy);
    }

    const sph::WendlandC2Stencil &stencil = plan.stencil();
    result.stencil_status = stencil.status;

    sph::DensityField candidate{};
    if (config.mode == DensityMode::ConservativeReference) {
      result.evaluation = density_engine_.evaluateStencil(
          grid_, stencil, config.boundary_policy, candidate);
    } else {
      const bool cache_eligible = plan.generation() != 0U;
      result.preparation_cache_eligible = cache_eligible;
      const bool cache_hit =
          cache_eligible && prepared_density_cache_valid_ &&
          prepared_density_cache_plan_generation_ == plan.generation() &&
          prepared_density_cache_grid_revision_ == grid_.revision();
      if (cache_hit) {
        result.preparation.status = sph::DensityEvaluationStatus::Valid;
        result.preparation.diagnostics =
            prepared_density_cache_.source_diagnostics;
        result.preparation_cache_hit = true;
      } else {
        result.preparation_executed = true;
        result.preparation = vectorized_density_engine_.prepareStencil(
            grid_, stencil, config.boundary_policy, prepared_density_scratch_);
        if (!result.preparation.valid()) {
          result.status = PipelineDensityStatus::PreparationRejected;
          return recordDensityResult(result, config.oracle_policy);
        }
        if (cache_eligible) {
          prepared_density_cache_ = prepared_density_scratch_;
          prepared_density_cache_plan_generation_ = plan.generation();
          prepared_density_cache_grid_revision_ = grid_.revision();
          prepared_density_cache_valid_ = true;
        }
      }
      result.evaluation = vectorized_density_engine_.evaluatePreparedStencil(
          cache_hit ? prepared_density_cache_ : prepared_density_scratch_,
          stencil, candidate);
    }
    if (!result.evaluation.valid()) {
      result.status = PipelineDensityStatus::EvaluationRejected;
      return recordDensityResult(result, config.oracle_policy);
    }
    if (config.boundary_policy ==
            sph::DensityBoundaryPolicy::RenormalizeSource &&
        !result.evaluation.massConserved(config.absolute_mass_tolerance,
                                         config.relative_mass_tolerance)) {
      result.status = PipelineDensityStatus::MassBudgetExceeded;
      return recordDensityResult(result, config.oracle_policy);
    }

    if (shouldExecuteOracle(plan, result)) {
      sph::DensityField reference{};
      result.oracle_executed = true;
      result.oracle_evaluation = density_engine_.evaluateStencil(
          grid_, stencil, config.boundary_policy, reference);
      if (!result.oracle_evaluation.valid()) {
        result.status = PipelineDensityStatus::OracleRejected;
        return recordDensityResult(result, config.oracle_policy);
      }
      result.parity = sph::evaluateDensityParity(
          reference, result.oracle_evaluation, candidate, result.evaluation,
          config.parity_budget);
      if (!result.parity.accepted &&
          config.oracle_policy == DensityOraclePolicy::Enforce) {
        result.status = PipelineDensityStatus::ParityBudgetExceeded;
        return recordDensityResult(result, config.oracle_policy);
      }
    }

    density_ = candidate;
    pde_state_.rho = candidate.rho;
    result.status = PipelineDensityStatus::Applied;
    return recordDensityResult(result, config.oracle_policy);
  }

  [[nodiscard]] bool
  shouldExecuteOracle(const DensityExecutionPlan &plan,
                      PipelineDensityResult &result) noexcept {
    const DensityPipelineConfig &config = plan.config();
    if (config.oracle_policy == DensityOraclePolicy::Disabled) {
      return false;
    }
    if (oracle_sampling_plan_generation_ != plan.generation()) {
      oracle_sampling_plan_generation_ = plan.generation();
      oracle_sampling_ordinal_ = 0U;
    }
    saturatingIncrement(oracle_sampling_ordinal_);
    result.oracle_sample_ordinal = oracle_sampling_ordinal_;
    result.oracle_sample_eligible = true;
    const bool execute =
        config.oracle_policy == DensityOraclePolicy::Enforce ||
        config.oracle_sample_interval == 1U || oracle_sampling_ordinal_ == 1U ||
        (oracle_sampling_ordinal_ - 1U) % config.oracle_sample_interval == 0U;
    result.oracle_sample_skipped = !execute;
    return execute;
  }
  static void saturatingIncrement(std::uint64_t &value) noexcept {
    if (value != std::numeric_limits<std::uint64_t>::max()) {
      ++value;
    }
  }

  static void saturatingAdd(std::uint64_t &destination,
                            const std::uint64_t value) noexcept {
    const std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
    destination = value > maximum - destination ? maximum : destination + value;
  }

  [[nodiscard]] PipelineDensityResult
  recordDensityResult(const PipelineDensityResult &result,
                      const DensityOraclePolicy oracle_policy) noexcept {
    DensityRuntimeCounters &counters = density_telemetry_.counters;
    saturatingIncrement(counters.attempts);
    switch (result.status) {
    case PipelineDensityStatus::Applied:
      saturatingIncrement(counters.applied);
      break;
    case PipelineDensityStatus::InvalidConfiguration:
      saturatingIncrement(counters.invalid_configuration);
      break;
    case PipelineDensityStatus::PreparationRejected:
      saturatingIncrement(counters.preparation_rejected);
      break;
    case PipelineDensityStatus::EvaluationRejected:
      saturatingIncrement(counters.evaluation_rejected);
      break;
    case PipelineDensityStatus::MassBudgetExceeded:
      saturatingIncrement(counters.mass_budget_exceeded);
      break;
    case PipelineDensityStatus::ResyncRequired:
      saturatingIncrement(counters.resync_required);
      break;
    case PipelineDensityStatus::OracleRejected:
      saturatingIncrement(counters.oracle_rejected);
      break;
    case PipelineDensityStatus::ParityBudgetExceeded:
      saturatingIncrement(counters.parity_budget_exceeded);
      break;
    case PipelineDensityStatus::NoActivePlan:
      saturatingIncrement(counters.no_active_plan);
      break;
    }
    if (result.oracle_executed) {
      saturatingIncrement(counters.oracle_executions);
      if (oracle_policy == DensityOraclePolicy::Observe) {
        saturatingIncrement(counters.oracle_observations);
      } else if (oracle_policy == DensityOraclePolicy::Enforce) {
        saturatingIncrement(counters.oracle_enforcements);
      }
      if (!result.parity.accepted) {
        saturatingIncrement(counters.oracle_parity_failures);
      }
    }
    if (result.oracle_sample_eligible) {
      saturatingIncrement(counters.oracle_sampling_candidates);
    }
    if (result.oracle_sample_skipped) {
      saturatingIncrement(counters.oracle_samples_skipped);
    }
    saturatingAdd(counters.active_sources_evaluated,
                  result.evaluation.diagnostics.active_sources);
    saturatingAdd(counters.boundary_corrections,
                  result.evaluation.diagnostics.boundary_corrected_sources);
    if (result.preparation_cache_hit) {
      saturatingIncrement(counters.preparation_cache_hits);
    } else if (result.preparation_executed &&
               !result.preparation_cache_eligible) {
      saturatingIncrement(counters.preparation_cache_bypasses);
    } else if (result.preparation_executed &&
               result.preparation_cache_eligible) {
      saturatingIncrement(counters.preparation_cache_misses);
    }
    density_telemetry_.last_result = result;
    saturatingIncrement(density_telemetry_.last_result_sequence);
    density_telemetry_.has_last_result = true;
    return result;
  }

  [[nodiscard]] static bool
  validDensityConfig(const DensityPipelineConfig &config) noexcept {
    const bool supported_mode =
        config.mode == DensityMode::LegacyReference ||
        config.mode == DensityMode::ConservativeReference ||
        config.mode == DensityMode::ConservativePrepared;
    const bool supported_oracle =
        config.oracle_policy == DensityOraclePolicy::Disabled ||
        config.oracle_policy == DensityOraclePolicy::Observe ||
        config.oracle_policy == DensityOraclePolicy::Enforce;
    const bool oracle_combination =
        config.oracle_policy == DensityOraclePolicy::Disabled ||
        config.mode == DensityMode::ConservativePrepared;
    const bool valid_sampling =
        config.oracle_sample_interval != 0U &&
        (config.oracle_policy != DensityOraclePolicy::Enforce ||
         config.oracle_sample_interval == 1U);
    const sph::DensityParityBudget &budget = config.parity_budget;
    const bool valid_parity_budget =
        budget.absolute_cell_tolerance >= 0.0 &&
        std::isfinite(budget.absolute_cell_tolerance) &&
        budget.relative_cell_tolerance >= 0.0 &&
        std::isfinite(budget.relative_cell_tolerance) &&
        budget.relative_floor > 0.0 && std::isfinite(budget.relative_floor) &&
        budget.mass_tolerance >= 0.0 && std::isfinite(budget.mass_tolerance) &&
        budget.first_moment_tolerance >= 0.0 &&
        std::isfinite(budget.first_moment_tolerance);
    return supported_mode && supported_oracle && oracle_combination &&
           valid_sampling && valid_parity_budget &&
           config.smoothing_length_ticks > 0.0F &&
           std::isfinite(config.smoothing_length_ticks) &&
           config.tick_spacing > 0.0F && std::isfinite(config.tick_spacing) &&
           config.absolute_mass_tolerance >= 0.0 &&
           std::isfinite(config.absolute_mass_tolerance) &&
           config.relative_mass_tolerance >= 0.0 &&
           std::isfinite(config.relative_mass_tolerance);
  }

  [[nodiscard]] static ProcessStatus
  mapStatus(const shadow::ApplyStatus status) noexcept {
    switch (status) {
    case shadow::ApplyStatus::UnknownOrder:
      return ProcessStatus::UnknownOrder;
    case shadow::ApplyStatus::Capacity:
      return ProcessStatus::Capacity;
    case shadow::ApplyStatus::Unsupported:
      return ProcessStatus::Unsupported;
    case shadow::ApplyStatus::Invalid:
      return ProcessStatus::InvalidRecord;
    case shadow::ApplyStatus::Ignored:
      return ProcessStatus::Ignored;
    case shadow::ApplyStatus::Applied:
      return ProcessStatus::Applied;
    }
    return ProcessStatus::InvalidRecord;
  }

  sequencing::SequenceAnalyzer sequence_{};
  shadow::ShadowOrderBook<OrderCapacity> shadow_{};
  grid::CircularGrid grid_{};
  features::FeatureEngine features_{};
  sph::DensityEngine density_engine_{};
  sph::VectorizedDensityEngine vectorized_density_engine_{};
  sph::DensityField density_{};
  pde::PdeState pde_state_{};
  pde::MassLedger<pde::kWidth> ledger_{};
  pde::OperatorSplitSolver pde_solver_;
  pde::PdeForcingModel pde_forcing_model_{};
  pde::PdeAcceptanceGate pde_acceptance_gate_{};
  pde::BoundedPdeStepper pde_bounded_stepper_{};
  pde::PdeForcing pde_forcing_{};
  pde::PdeForcingExecutionPlan active_pde_forcing_plan_{};
  pde::PdeAcceptanceBudget active_pde_acceptance_budget_{};
  pde::PdeSubstepConfig active_pde_substep_config_{};
  PdeRuntimeTelemetry pde_telemetry_{};
  FeatureRuntimeTelemetry feature_telemetry_{};
  PressureRuntimeTelemetry pressure_telemetry_{};
  PressureSignalRuntimeTelemetry pressure_signal_telemetry_{};
  SignalPublicationRuntimeTelemetry signal_publication_telemetry_{};
  SignalDeliveryRuntimeTelemetry signal_delivery_telemetry_{};
  DensityEvaluationScheduler density_scheduler_;
  DensityRuntimeTelemetry density_telemetry_{};
  DensityExecutionPlan active_density_plan_{};
  features::MultiHorizonPressurePlan active_pressure_plan_{};
  signal::PressureSignalModel pressure_signal_model_{};
  signal::SignalPublisher signal_publisher_{};
  sph::ConservativeDensitySoA prepared_density_cache_{};
  sph::ConservativeDensitySoA prepared_density_scratch_{};
  std::uint64_t prepared_density_cache_plan_generation_{};
  std::uint64_t prepared_density_cache_grid_revision_{};
  std::uint64_t oracle_sampling_plan_generation_{};
  std::uint64_t oracle_sampling_ordinal_{};
  std::uint64_t last_pressure_plan_generation_{};
  std::uint64_t qualified_pressure_generation_{};
  std::uint64_t last_pressure_signal_plan_generation_{};
  std::uint64_t qualified_pressure_signal_generation_{};
  std::uint64_t last_applied_kinetic_sequence_{};
  bool prepared_density_cache_valid_{false};
  bool has_active_density_plan_{false};
  bool has_active_pde_forcing_plan_{false};
  bool has_active_pressure_plan_{false};
  bool pressure_downstream_ready_{false};
  bool has_active_pressure_signal_plan_{false};
  bool pressure_signal_downstream_ready_{false};
  bool multi_horizon_downstream_ready_{false};
  bool resync_required_{false};
  std::uint64_t qualified_ofi_generation_{};
};

} // namespace kinetic::pipeline
