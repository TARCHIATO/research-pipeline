#pragma once

#include "kinetic/signal/SignalQuarantineArchiveRecord.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::signal {

enum class PosixSignalQuarantineArchiveStatus : std::uint8_t {
  Persisted = 0,
  NotConfigured = 1,
  InvalidRequest = 2,
  WriteFaulted = 3,
  SyncFaulted = 4,
  ArchiveIdExhausted = 5,
  Faulted = 6,
};

struct PosixSignalQuarantineArchiveResult final {
  PosixSignalQuarantineArchiveStatus status{
      PosixSignalQuarantineArchiveStatus::NotConfigured};
  SignalQuarantineArchiveReceipt receipt{};
  std::uint64_t generation{};
  std::size_t record_bytes{};
  int system_error{};

  [[nodiscard]] bool persisted() const noexcept {
    return status == PosixSignalQuarantineArchiveStatus::Persisted;
  }
};

struct PosixSignalQuarantineArchiveCounters final {
  std::uint64_t descriptor_replacement_attempts{};
  std::uint64_t descriptor_replacements{};
  std::uint64_t descriptor_rejections{};
  std::uint64_t persist_attempts{};
  std::uint64_t persisted{};
  std::uint64_t invalid_requests{};
  std::uint64_t write_faults{};
  std::uint64_t sync_faults{};
  std::uint64_t faulted_rejections{};
};

// Single-supervisor-thread, synchronous control-plane sink. The runtime owns
// path selection and supplies an exclusively owned O_APPEND regular file.
class PosixSignalQuarantineArchive final {
public:
  PosixSignalQuarantineArchive() = default;
  PosixSignalQuarantineArchive(const PosixSignalQuarantineArchive &) = delete;
  PosixSignalQuarantineArchive &
  operator=(const PosixSignalQuarantineArchive &) = delete;
  ~PosixSignalQuarantineArchive() noexcept;

  [[nodiscard]] bool replaceDescriptorQuiescent(int source_descriptor) noexcept;
  [[nodiscard]] bool closeQuiescent() noexcept;
  [[nodiscard]] PosixSignalQuarantineArchiveResult
  persist(const SignalQuarantineArchiveRequest &request,
          const SignalWireFrame &frame) noexcept;

  [[nodiscard]] bool configured() const noexcept { return descriptor_ >= 0; }
  [[nodiscard]] bool faulted() const noexcept { return faulted_; }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::uint64_t nextArchiveId() const noexcept {
    return next_archive_id_;
  }
  [[nodiscard]] const PosixSignalQuarantineArchiveCounters &
  counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] PosixSignalQuarantineArchiveResult
  result(PosixSignalQuarantineArchiveStatus status,
         const SignalQuarantineArchiveReceipt &receipt = {},
         std::size_t record_bytes = 0U) const noexcept;
  void latchFault(PosixSignalQuarantineArchiveStatus status,
                  int system_error) noexcept;
  static void saturatingIncrement(std::uint64_t &value) noexcept;

  PosixSignalQuarantineArchiveCounters counters_{};
  std::uint64_t generation_{};
  std::uint64_t next_archive_id_{1U};
  int descriptor_{-1};
  int last_error_{};
  bool faulted_{false};
};

} // namespace kinetic::signal
