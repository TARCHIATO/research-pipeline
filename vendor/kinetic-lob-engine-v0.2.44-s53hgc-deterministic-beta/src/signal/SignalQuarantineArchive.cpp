#include "kinetic/signal/SignalQuarantineArchive.h"

#include <cstddef>

namespace kinetic::signal {
namespace {

constexpr std::uint32_t kFnvOffset = 2'166'136'261U;
constexpr std::uint32_t kFnvPrime = 16'777'619U;

template <typename Value>
void hashValue(std::uint32_t &hash, Value value) noexcept {
  for (std::size_t index = 0U; index < sizeof(Value); ++index) {
    hash ^= static_cast<std::uint8_t>(value & static_cast<Value>(0xFFU));
    hash *= kFnvPrime;
    value >>= 8U;
  }
}

} // namespace

std::uint32_t signalQuarantineArchiveChecksum(
    const SignalQuarantineArchiveRequest &request) noexcept {
  std::uint32_t hash = kFnvOffset;
  hashValue(hash, request.protocol_version);
  hashValue(hash, request.reserved);
  hashValue(hash, request.frame_bytes);
  hashValue(hash, request.quarantine_sequence);
  hashValue(hash, request.failed_session_id);
  hashValue(hash, request.failed_transport_generation);
  hashValue(hash, request.failed_output_epoch);
  hashValue(hash, request.recovery_output_epoch);
  hashValue(hash, request.frame_fingerprint);
  return hash;
}

std::uint32_t signalQuarantineArchiveChecksum(
    const SignalQuarantineArchiveReceipt &receipt) noexcept {
  std::uint32_t hash = kFnvOffset;
  hashValue(hash, receipt.protocol_version);
  hashValue(hash, receipt.reserved);
  hashValue(hash, receipt.committed_bytes);
  hashValue(hash, receipt.archive_id);
  hashValue(hash, receipt.durability_token);
  hashValue(hash, receipt.frame_fingerprint);
  hashValue(hash, receipt.request_checksum);
  return hash;
}

SignalQuarantineArchiveRequest makeSignalQuarantineArchiveRequest(
    const std::uint64_t quarantine_sequence,
    const std::uint64_t failed_session_id,
    const std::uint64_t failed_transport_generation,
    const std::uint64_t failed_output_epoch,
    const std::uint64_t recovery_output_epoch,
    const SignalWireFrame &frame) noexcept {
  SignalQuarantineArchiveRequest request{};
  request.quarantine_sequence = quarantine_sequence;
  request.failed_session_id = failed_session_id;
  request.failed_transport_generation = failed_transport_generation;
  request.failed_output_epoch = failed_output_epoch;
  request.recovery_output_epoch = recovery_output_epoch;
  request.frame_fingerprint = signalWireFrameFingerprint(frame);
  request.checksum = signalQuarantineArchiveChecksum(request);
  return request;
}

SignalQuarantineArchiveReceipt makeSignalQuarantineArchiveReceipt(
    const SignalQuarantineArchiveRequest &request,
    const std::uint64_t archive_id,
    const std::uint64_t durability_token) noexcept {
  SignalQuarantineArchiveReceipt receipt{};
  receipt.committed_bytes = request.frame_bytes;
  receipt.archive_id = archive_id;
  receipt.durability_token = durability_token;
  receipt.frame_fingerprint = request.frame_fingerprint;
  receipt.request_checksum = request.checksum;
  receipt.checksum = signalQuarantineArchiveChecksum(receipt);
  return receipt;
}

bool validateSignalQuarantineArchiveRequest(
    const SignalQuarantineArchiveRequest &request,
    const SignalWireFrame &frame) noexcept {
  return request.protocol_version == kSignalQuarantineArchiveProtocolVersion &&
         request.reserved == 0U &&
         request.frame_bytes == kSignalWireFrameBytes &&
         request.quarantine_sequence != 0U && request.failed_session_id != 0U &&
         request.failed_transport_generation != 0U &&
         request.failed_output_epoch != 0U &&
         request.failed_output_epoch != UINT64_MAX &&
         request.recovery_output_epoch == request.failed_output_epoch + 1U &&
         request.frame_fingerprint == signalWireFrameFingerprint(frame) &&
         request.checksum == signalQuarantineArchiveChecksum(request);
}

bool validateSignalQuarantineArchiveReceipt(
    const SignalQuarantineArchiveRequest &request,
    const SignalQuarantineArchiveReceipt &receipt) noexcept {
  return receipt.protocol_version == kSignalQuarantineArchiveProtocolVersion &&
         receipt.reserved == 0U &&
         receipt.committed_bytes == request.frame_bytes &&
         receipt.archive_id != 0U && receipt.durability_token != 0U &&
         receipt.frame_fingerprint == request.frame_fingerprint &&
         receipt.request_checksum == request.checksum &&
         receipt.checksum == signalQuarantineArchiveChecksum(receipt);
}

} // namespace kinetic::signal
