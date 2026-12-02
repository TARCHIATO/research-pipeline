#pragma once

#include "kinetic/signal/SignalPublication.h"

#include <cstdint>

namespace kinetic::signal {

enum class SignalEpochGateStatus : std::uint8_t {
  Accepted = 0,
  ResetRequired = 1,
  ResetPending = 2,
  InvalidRecord = 3,
  EpochRegression = 4,
  EpochJump = 5,
  PublicationDiscontinuity = 6,
  KineticSequenceRegression = 7,
  NoPendingReset = 8,
  ResetEpochMismatch = 9,
  Faulted = 10,
};

struct SignalEpochGateResult final {
  SignalEpochGateStatus status{SignalEpochGateStatus::InvalidRecord};
  PublishedSignalRecord record{};
  std::uint64_t active_epoch{};
  std::uint64_t pending_epoch{};

  [[nodiscard]] bool accepted() const noexcept {
    return status == SignalEpochGateStatus::Accepted;
  }
};

struct SignalEpochGateCounters final {
  std::uint64_t observations{};
  std::uint64_t accepted{};
  std::uint64_t reset_required{};
  std::uint64_t reset_pending{};
  std::uint64_t invalid_records{};
  std::uint64_t epoch_regressions{};
  std::uint64_t epoch_jumps{};
  std::uint64_t publication_discontinuities{};
  std::uint64_t kinetic_regressions{};
  std::uint64_t reset_acknowledgements{};
  std::uint64_t invalid_acknowledgements{};
  std::uint64_t quiescent_seeds{};
  std::uint64_t invalid_seeds{};
  std::uint64_t faulted_rejections{};
};

class SignalEpochGate final {
public:
  [[nodiscard]] SignalEpochGateResult
  observe(const PublishedSignalRecord &record) noexcept;

  [[nodiscard]] SignalEpochGateResult
  acknowledgeReset(std::uint64_t output_epoch) noexcept;

  // The consumer must be stopped. Lifetime counters are retained.
  [[nodiscard]] bool
  seedQuiescent(std::uint64_t output_epoch,
                std::uint64_t last_publication_sequence,
                std::uint64_t last_kinetic_sequence) noexcept;

  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] bool resetPending() const noexcept { return has_pending_; }
  [[nodiscard]] std::uint64_t activeEpoch() const noexcept {
    return active_epoch_;
  }
  [[nodiscard]] std::uint64_t pendingEpoch() const noexcept {
    return has_pending_ ? pending_record_.output_epoch : 0U;
  }
  [[nodiscard]] const SignalEpochGateCounters &counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalEpochGateResult
  reject(const PublishedSignalRecord &record, SignalEpochGateStatus status,
         std::uint64_t &counter) noexcept;
  [[nodiscard]] SignalEpochGateResult
  accept(const PublishedSignalRecord &record) noexcept;
  [[nodiscard]] SignalEpochGateResult
  currentResult(SignalEpochGateStatus status,
                const PublishedSignalRecord &record = {}) const noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PublishedSignalRecord pending_record_{};
  SignalEpochGateCounters counters_{};
  std::uint64_t active_epoch_{1U};
  std::uint64_t last_publication_sequence_{};
  std::uint64_t last_kinetic_sequence_{};
  bool has_record_{false};
  bool has_pending_{false};
  bool faulted_{false};
};

} // namespace kinetic::signal
