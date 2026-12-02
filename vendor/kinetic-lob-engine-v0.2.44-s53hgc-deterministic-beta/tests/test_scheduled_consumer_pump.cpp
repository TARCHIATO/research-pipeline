#include "kinetic/ipc/ConsumerPump.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::contract::CanonicalRecord
addRecord(const std::uint64_t sequence, const std::int32_t price) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = price;
  record.size_lots = sequence + 1U;
  return record;
}

} // namespace

int main() {
  using Data = kinetic::ipc::DataRing<8U>;
  using Controls = kinetic::ipc::ControlRing<8U>;
  using Pipeline = kinetic::pipeline::KineticPipeline<16U>;
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters, {2U, 100U, 0U});
  kinetic::pipeline::DensityPipelineConfig config{};
  const auto plan = Pipeline::buildDensityExecutionPlan(config, 1U);
  assert(pipeline.activateDensityExecutionPlan(plan, 1'000U).activated());

  Data data{};
  Controls controls{};
  kinetic::ipc::ControlBlock block{};
  kinetic::ipc::ConsumerPump<8U, 8U, 16U> pump(data, controls, block, pipeline,
                                               7U);

  assert(data.tryPush(addRecord(1U, 0)));
  assert(data.tryPush(addRecord(2U, 1)));
  auto result = pump.pollScheduled(8U, 1'000U);
  assert(result.consumer.applied_records == 2U);
  assert(result.density_checked);
  assert(result.density.applied());
  assert(result.density.decision.trigger ==
         kinetic::pipeline::DensityScheduleTrigger::Initial);

  assert(data.tryPush(addRecord(3U, 2)));
  result = pump.pollScheduled(8U, 1'050U);
  assert(result.consumer.applied_records == 1U);
  assert(result.density.status ==
         kinetic::pipeline::ScheduledDensityStatus::NotDue);
  assert(result.density.decision.disposition ==
         kinetic::pipeline::DensityScheduleDisposition::Waiting);

  result = pump.pollScheduled(8U, 1'100U);
  assert(!result.consumer.progress);
  assert(result.density.applied());
  assert(result.density.decision.trigger ==
         kinetic::pipeline::DensityScheduleTrigger::ElapsedTime);

  kinetic::contract::ControlRecord gap{};
  gap.type = kinetic::contract::ControlType::Gap;
  gap.session_id = 7U;
  assert(controls.tryPush(gap));
  result = pump.pollScheduled(8U, 1'101U);
  assert(result.consumer.state == kinetic::ipc::ConsumerState::ResyncRequired);
  assert(!result.density_checked);
  return 0;
}
