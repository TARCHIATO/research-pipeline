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

} // namespace

int main() {
  using Queue = kinetic::signal::BoundedSignalPublicationQueue<2U>;
  using kinetic::pipeline::PipelineSignalDeliveryStatus;
  using kinetic::signal::SignalQueueStatus;

  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  Queue queue{};
  assert(configure(pipeline));

  assert(pipeline.processEvent(7U, add(1U), 1'100U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  auto result = pipeline.publishPressureSignalTo(queue, 2'000U);
  assert(result.enqueued());
  assert(result.publication.publication.record.publication_sequence == 1U);
  assert(result.publication.publication.record.output_epoch == 1U);

  assert(pipeline.processEvent(7U, add(2U), 1'200U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignalTo(queue, 2'100U);
  assert(result.enqueued());
  assert(result.publication.publication.record.publication_sequence == 2U);
  assert(!queue.producerReady());

  assert(pipeline.processEvent(7U, add(3U), 1'300U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignalTo(queue, 2'200U);
  assert(result.status == PipelineSignalDeliveryStatus::SinkBackpressure);
  assert(result.queue_status == SignalQueueStatus::Full);
  assert(pipeline.signalPublicationTelemetry().counters.attempts == 2U);
  assert(queue.producerCounters().attempts == 2U);

  auto popped = queue.tryPop();
  assert(popped.popped());
  assert(popped.record.publication_sequence == 1U);
  result = pipeline.publishPressureSignalTo(queue, 2'200U);
  assert(result.enqueued());
  assert(result.publication.publication.record.publication_sequence == 3U);
  assert(result.publication.publication.record.kinetic_sequence == 3U);

  popped = queue.tryPop();
  assert(popped.record.publication_sequence == 2U);
  popped = queue.tryPop();
  assert(popped.record.publication_sequence == 3U);
  assert(queue.tryPop().status == SignalQueueStatus::Empty);

  assert(pipeline.processEvent(7U, add(4U), 1'400U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignalTo(queue, 2'199U);
  assert(result.status == PipelineSignalDeliveryStatus::PublicationRejected);
  assert(result.publication.publication.status ==
         kinetic::signal::SignalPublicationStatus::TimeRegression);
  result = pipeline.publishPressureSignalTo(queue, 2'300U);
  assert(result.enqueued());
  assert(result.publication.publication.record.publication_sequence == 4U);

  auto corrupted = result.publication.publication.record;
  corrupted.score += 1.0F;
  assert(queue.tryEnqueue(corrupted).status ==
         SignalQueueStatus::InvalidRecord);
  assert(pipeline.processEvent(7U, add(5U), 1'500U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  result = pipeline.publishPressureSignalTo(queue, 2'400U);
  assert(result.status == PipelineSignalDeliveryStatus::SinkFaulted);
  assert(result.queue_status == SignalQueueStatus::Faulted);
  assert(pipeline.recoverSignalDeliveryQueueQuiescent(queue));
  assert(!queue.faulted());
  result = pipeline.publishPressureSignalTo(queue, 2'400U);
  assert(result.enqueued());
  assert(result.publication.publication.record.publication_sequence == 5U);
  assert(result.publication.publication.record.kinetic_sequence == 5U);
  assert(result.publication.publication.record.output_epoch == 2U);
  popped = queue.tryPop();
  assert(popped.popped());
  assert(popped.record.publication_sequence == 5U);

  const auto &delivery = pipeline.signalDeliveryTelemetry().counters;
  assert(delivery.attempts == 8U);
  assert(delivery.enqueued == 5U);
  assert(delivery.sink_backpressure == 1U);
  assert(delivery.publication_rejections == 1U);
  assert(delivery.sink_faulted == 1U);
  assert(delivery.enqueue_rejections == 0U);
  return 0;
}
