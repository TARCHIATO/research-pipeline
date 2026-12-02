#pragma once

#include "kinetic/signal/SignalWireCodec.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalQuarantineArchiveProtocolVersion = 1U;

struct SignalQuarantineArchiveRequest final {
  std::uint16_t protocol_version{kSignalQuarantineArchiveProtocolVersion};
  std::uint16_t reserved{};
  std::uint32_t frame_bytes{static_cast<std::uint32_t>(kSignalWireFrameBytes)};
  std::uint64_t quarantine_sequence{};
  std::uint64_t failed_session_id{};
  std::uint64_t failed_transport_generation{};
  std::uint64_t failed_output_epoch{};
  std::uint64_t recovery_output_epoch{};
  std::uint64_t frame_fingerprint{};
  std::uint32_t checksum{};
};

struct SignalQuarantineArchiveReceipt final {
  std::uint16_t protocol_version{kSignalQuarantineArchiveProtocolVersion};
  std::uint16_t reserved{};
  std::uint32_t committed_bytes{};
  std::uint64_t archive_id{};
  std::uint64_t durability_token{};
  std::uint64_t frame_fingerprint{};
  std::uint32_t request_checksum{};
  std::uint32_t checksum{};
};

[[nodiscard]] std::uint32_t signalQuarantineArchiveChecksum(
    const SignalQuarantineArchiveRequest &request) noexcept;
[[nodiscard]] std::uint32_t signalQuarantineArchiveChecksum(
    const SignalQuarantineArchiveReceipt &receipt) noexcept;

[[nodiscard]] SignalQuarantineArchiveRequest makeSignalQuarantineArchiveRequest(
    std::uint64_t quarantine_sequence, std::uint64_t failed_session_id,
    std::uint64_t failed_transport_generation,
    std::uint64_t failed_output_epoch, std::uint64_t recovery_output_epoch,
    const SignalWireFrame &frame) noexcept;

[[nodiscard]] SignalQuarantineArchiveReceipt makeSignalQuarantineArchiveReceipt(
    const SignalQuarantineArchiveRequest &request, std::uint64_t archive_id,
    std::uint64_t durability_token) noexcept;

[[nodiscard]] bool validateSignalQuarantineArchiveRequest(
    const SignalQuarantineArchiveRequest &request,
    const SignalWireFrame &frame) noexcept;
[[nodiscard]] bool validateSignalQuarantineArchiveReceipt(
    const SignalQuarantineArchiveRequest &request,
    const SignalQuarantineArchiveReceipt &receipt) noexcept;

} // namespace kinetic::signal
