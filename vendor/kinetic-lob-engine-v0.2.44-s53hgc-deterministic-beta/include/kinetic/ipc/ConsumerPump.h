#pragma once

#include "kinetic/contract/ControlRecord.h"
#include "kinetic/ipc/ControlBlock.h"
#include "kinetic/ipc/SpscRingAliases.h"
#include "kinetic/pipeline/KineticPipeline.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::ipc {

enum class ConsumerState : std::uint8_t {
  Running = 0,
  ResyncRequired = 1,
  Stopped = 2,
};

struct ConsumerPollResult final {
  std::size_t control_records{};
  std::size_t data_records{};
  std::size_t applied_records{};
  std::size_t suppressed_records{};
  std::size_t rejected_records{};
  ConsumerState state{ConsumerState::Running};
  bool progress{false};
};

struct ScheduledConsumerPollResult final {
  ConsumerPollResult consumer{};
  pipeline::ScheduledDensityResult density{};
  bool density_checked{false};
};

// Bounded single-consumer adapter for the two published rings. Control has
// priority by design: a recovery record is observed before more data can be
// interpreted. No callback, allocation, clock read or blocking operation is
// performed in poll().
template <std::size_t DataCapacity, std::size_t ControlCapacity,
          std::size_t OrderCapacity>
class ConsumerPump final {
public:
  using DataQueue = DataRing<DataCapacity>;
  using ControlQueue = ControlRing<ControlCapacity>;
  using Pipeline = pipeline::KineticPipeline<OrderCapacity>;

  ConsumerPump(DataQueue &data_queue, ControlQueue &control_queue,
               ControlBlock &control_block, Pipeline &pipeline,
               const std::uint64_t session_id) noexcept
      : data_queue_(data_queue), control_queue_(control_queue),
        control_block_(control_block), pipeline_(pipeline),
        session_id_(session_id) {}

  [[nodiscard]] ConsumerPollResult poll(const std::size_t budget) noexcept {
    return pollImpl<false>(budget, 0U);
  }

  [[nodiscard]] ScheduledConsumerPollResult
  pollScheduled(const std::size_t budget, const std::uint64_t now_ns) noexcept {
    ScheduledConsumerPollResult result{};
    result.consumer = pollImpl<true>(budget, now_ns);
    if (state_ == ConsumerState::Running) {
      result.density_checked = true;
      result.density = pipeline_.evaluateDensityIfDue(now_ns);
    }
    return result;
  }

  [[nodiscard]] bool restoreFromSnapshot(
      const snapshot::SnapshotData &snapshot,
      const std::span<const contract::CanonicalRecord> add_records) noexcept {
    if (!pipeline_.restoreFromSnapshot(snapshot, add_records)) {
      return false;
    }
    finishSnapshotRestore(snapshot.session_id);
    return true;
  }

  [[nodiscard]] bool restoreFromSnapshot(
      const snapshot::SnapshotData &snapshot,
      const std::span<const contract::CanonicalRecord> add_records,
      const std::uint64_t now_ns) noexcept {
    if (!pipeline_.restoreFromSnapshot(snapshot, add_records, now_ns)) {
      return false;
    }
    finishSnapshotRestore(snapshot.session_id);
    return true;
  }

  [[nodiscard]] ConsumerState state() const noexcept { return state_; }
  [[nodiscard]] std::uint64_t sessionId() const noexcept { return session_id_; }

private:
  template <bool ObserveDensitySchedule>
  [[nodiscard]] ConsumerPollResult
  pollImpl(const std::size_t budget, const std::uint64_t now_ns) noexcept {
    ConsumerPollResult result{};
    result.state = state_;
    for (std::size_t processed = 0U; processed < budget; ++processed) {
      contract::ControlRecord control{};
      if (control_queue_.tryPop(control)) {
        handleControl(control);
        ++result.control_records;
        result.progress = true;
        continue;
      }

      contract::CanonicalRecord record{};
      if (!data_queue_.tryPop(record)) {
        break;
      }
      ++result.data_records;
      result.progress = true;
      if (state_ != ConsumerState::Running) {
        ++result.suppressed_records;
        continue;
      }
      const pipeline::ProcessResult process = [&]() noexcept {
        if constexpr (ObserveDensitySchedule) {
          return pipeline_.processEvent(session_id_, record, now_ns);
        }
        return pipeline_.processEvent(session_id_, record);
      }();
      if (process.status == pipeline::ProcessStatus::Applied) {
        ++result.applied_records;
      } else {
        ++result.rejected_records;
      }
      if (process.status == pipeline::ProcessStatus::Gap ||
          process.status == pipeline::ProcessStatus::Reorder ||
          process.status == pipeline::ProcessStatus::SessionChanged ||
          process.status == pipeline::ProcessStatus::ResyncRequired) {
        enterResync();
      }
    }
    result.state = state_;
    return result;
  }

  void finishSnapshotRestore(const std::uint64_t session_id) noexcept {
    session_id_ = session_id;
    state_ = ConsumerState::Running;
    control_block_.clearState(StateResyncRequired);
  }
  void enterResync() noexcept {
    state_ = ConsumerState::ResyncRequired;
    control_block_.setState(StateResyncRequired);
  }

  void handleControl(const contract::ControlRecord &record) noexcept {
    switch (record.type) {
    case contract::ControlType::Gap:
    case contract::ControlType::Reorder:
    case contract::ControlType::SessionReplacement:
    case contract::ControlType::Overflow:
    case contract::ControlType::Quality:
    case contract::ControlType::SnapshotReady:
      enterResync();
      if (record.type == contract::ControlType::SessionReplacement &&
          record.session_id != 0U) {
        session_id_ = record.session_id;
      }
      break;
    case contract::ControlType::Duplicate:
    case contract::ControlType::Invalid:
      break;
    case contract::ControlType::Shutdown:
      state_ = ConsumerState::Stopped;
      control_block_.setState(StateShutdown);
      break;
    }
  }

  DataQueue &data_queue_;
  ControlQueue &control_queue_;
  ControlBlock &control_block_;
  Pipeline &pipeline_;
  std::uint64_t session_id_{};
  ConsumerState state_{ConsumerState::Running};
};

} // namespace kinetic::ipc
