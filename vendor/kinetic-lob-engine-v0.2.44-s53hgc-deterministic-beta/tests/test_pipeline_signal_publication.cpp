#include "kinetic/pipeline/KineticPipeline.h"

#include <cassert>
#include <cstdint>

namespace {

using Pipeline = kinetic::pipeline::KineticPipeline<16U>;

kinetic::features::OfiDeploymentEvidence ofiEvidence() noexcept {
  kinetic::features::OfiDeploymentEvidence value{};
  value.plan_generation = 1U;
  value.horizon_count = 3U;
  value.sample_count = 20'000U;
  value.direct_p50_ns = 24U;
  value.direct_p99_ns = 30U;
  value.pipeline_p50_ns = 120U;
  value.pipeline_p99_ns = 180U;
  value.pipeline_p999_ns = 300U;
  value.incremental_p50_ns = 10U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

kinetic::features::PressureDeploymentEvidence pressureEvidence() noexcept {
  kinetic::features::PressureDeploymentEvidence value{};
  value.pressure_plan_generation = 10U;
  value.ofi_plan_generation = 1U;
  value.horizon_count = 3U;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 15U;
  value.direct_p99_ns = 25U;
  value.direct_p999_ns = 40U;
  value.pipeline_p50_ns = 45U;
  value.pipeline_p99_ns = 75U;
  value.pipeline_p999_ns = 150U;
  value.ownership_p50_ns = 30U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

kinetic::signal::SignalDeploymentEvidence signalEvidence() noexcept {
  kinetic::signal::SignalDeploymentEvidence value{};
  value.signal_plan_generation = 20U;
  value.pressure_plan_generation = 10U;
  value.sample_count = 100'000U;
  value.direct_p50_ns = 30U;
  value.direct_p99_ns = 50U;
  value.event_p50_ns = 150U;
  value.event_p99_ns = 250U;
  value.end_to_end_p50_ns = 300U;
  value.end_to_end_p99_ns = 500U;
  value.end_to_end_p999_ns = 750U;
  value.incremental_p50_ns = 150U;
  value.owner_thread_affinity = true;
  value.target_host_qualified = true;
  value.sanitizers_qualified = true;
  return value;
}

kinetic::contract::CanonicalRecord add(const std::uint64_t sequence) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = 0;
  record.size_lots = 500U;
  return record;
}

bool configure(Pipeline &pipeline) noexcept {
  kinetic::features::MultiHorizonOfiConfig ofi_config{};
  ofi_config.half_life_ns = {100U, 200U, 400U, 0U};
  ofi_config.horizon_count = 3U;
  const auto ofi = Pipeline::buildMultiHorizonOfiPlan(ofi_config, 1U);
  kinetic::features::OfiDeploymentBudget ofi_budget{};
  if (!pipeline
           .activateQualifiedMultiHorizonOfiPlan(ofi, ofi_budget, ofiEvidence(),
                                                 1'000U)
           .activated()) {
    return false;
  }
  kinetic::features::MultiHorizonPressureConfig pressure_config{};
  const auto pressure =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 10U, 1U);
  kinetic::features::PressureDeploymentBudget pressure_budget{};
  if (!pipeline
           .activateQualifiedMultiHorizonPressurePlan(pressure, pressure_budget,
                                                      pressureEvidence())
           .activated()) {
    return false;
  }
  kinetic::signal::PressureSignalConfig signal_config{};
  const auto signal =
      Pipeline::buildPressureSignalPlan(signal_config, 20U, 10U);
  kinetic::signal::SignalDeploymentBudget signal_budget{};
  return pipeline
      .activateQualifiedPressureSignalPlan(signal, signal_budget,
                                           signalEvidence())
      .activated();
}

} // namespace

int main() {
  using kinetic::pipeline::PipelineSignalPublicationStatus;
  using kinetic::signal::SignalPublicationStatus;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  assert(configure(pipeline));

  auto result = pipeline.publishPressureSignal(2'000U);
  assert(result.status == PipelineSignalPublicationStatus::PublicationRejected);
  assert(result.publication.status == SignalPublicationStatus::InvalidInput);

  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignal(2'000U);
  assert(result.published());
  assert(result.publication.record.publication_sequence == 1U);
  assert(result.publication.record.kinetic_sequence == 1U);
  assert(kinetic::signal::SignalPublisher::verify(result.publication.record));

  result = pipeline.publishPressureSignal(2'001U);
  assert(result.status == PipelineSignalPublicationStatus::PublicationRejected);
  assert(result.publication.status ==
         SignalPublicationStatus::SequenceRegression);

  assert(pipeline.processEvent(7U, add(2U), 1'200U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignal(1'999U);
  assert(result.publication.status == SignalPublicationStatus::TimeRegression);
  result = pipeline.publishPressureSignal(2'001U);
  assert(result.published());
  assert(result.publication.record.publication_sequence == 2U);
  assert(result.publication.record.kinetic_sequence == 2U);

  kinetic::features::MultiHorizonPressureConfig pressure_config{};
  const auto pressure2 =
      Pipeline::buildMultiHorizonPressurePlan(pressure_config, 11U, 1U);
  assert(pipeline.activateMultiHorizonPressurePlan(pressure2).activated());
  assert(pipeline.processEvent(7U, add(3U), 1'300U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignal(2'002U);
  assert(result.status == PipelineSignalPublicationStatus::SignalRejected);

  const auto &counters = pipeline.signalPublicationTelemetry().counters;
  assert(counters.attempts == 6U);
  assert(counters.published == 2U);
  assert(counters.signal_rejections == 1U);
  assert(counters.publication_rejections == 3U);
  assert(counters.invalid_input_rejections == 1U);
  assert(counters.sequence_regression_rejections == 1U);
  assert(counters.time_regression_rejections == 1U);
  return 0;
}
