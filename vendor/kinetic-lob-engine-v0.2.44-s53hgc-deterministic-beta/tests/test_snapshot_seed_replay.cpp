#include "kinetic/replay/ReplayHarness.h"

#include <array>
#include <cassert>
#include <cstdint>

static kinetic::contract::CanonicalRecord
addRecord(const std::uint64_t order_id, const std::int32_t price,
          const std::uint64_t quantity, const kinetic::contract::Side side) {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = 1U;
  record.feed_sequence = 1U;
  record.instrument_id = 42U;
  record.price_ticks = price;
  record.order_id = order_id;
  record.size_lots = quantity;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = side;
  return record;
}

static kinetic::contract::CanonicalRecord
executeRecord(const std::uint64_t sequence, const std::uint64_t order_id,
              const std::uint64_t quantity) {
  auto record = addRecord(order_id, 10, quantity, kinetic::contract::Side::Bid);
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.event_type = kinetic::contract::EventType::Execute;
  return record;
}

static kinetic::snapshot::SnapshotData makeSnapshot() {
  kinetic::snapshot::SnapshotData snapshot{};
  snapshot.session_id = 7U;
  snapshot.snapshot_sequence = 100U;
  snapshot.source_commit_sequence = 100U;
  snapshot.origin_tick = -128;
  snapshot.metadata_generation = 3U;
  snapshot.lut_generation = 2U;
  snapshot.rho.fill(0.25F);
  return snapshot;
}

static kinetic::pde::PdeParameters parameters() {
  kinetic::pde::PdeParameters value{};
  value.dx = 1.0F;
  value.viscosity = 0.0F;
  return value;
}

int main() {
  std::array seed_records{
      addRecord(500U, 10, 8U, kinetic::contract::Side::Bid),
      addRecord(501U, 11, 4U, kinetic::contract::Side::Ask),
  };
  kinetic::replay::ReplayHarness<16U> harness(parameters());
  assert(harness.restoreFromSnapshot(makeSnapshot(), seed_records));
  assert(!harness.pipeline().resyncRequired());
  assert(harness.pipeline().shadow().quantity(500U) == 8U);
  assert(harness.pipeline().shadow().quantity(501U) == 4U);
  assert(harness.pipeline().features().bid_depth == 8.0F);
  assert(harness.pipeline().features().ask_depth == 4.0F);
  assert(harness.pipeline().features().ofi == 0.0F);

  const auto result = harness.process(7U, executeRecord(101U, 500U, 3U));
  assert(result.status == kinetic::pipeline::ProcessStatus::Applied);
  assert(result.quantity_before == 8U && result.quantity_after == 5U);
  assert(harness.pipeline().shadow().quantity(500U) == 5U);
  assert(harness.summary().oracle_mismatches == 0U);

  kinetic::replay::ReplayHarness<16U> invalid_harness(parameters());
  auto invalid_snapshot = makeSnapshot();
  invalid_snapshot.rho[12U] = -1.0F;
  assert(!invalid_harness.restoreFromSnapshot(invalid_snapshot, seed_records));
  assert(invalid_harness.pipeline().shadow().activeCount() == 0U);

  auto duplicate_seed = seed_records;
  duplicate_seed[1U].order_id = duplicate_seed[0U].order_id;
  assert(!invalid_harness.restoreFromSnapshot(makeSnapshot(), duplicate_seed));
  assert(invalid_harness.pipeline().shadow().activeCount() == 0U);
  return 0;
}
