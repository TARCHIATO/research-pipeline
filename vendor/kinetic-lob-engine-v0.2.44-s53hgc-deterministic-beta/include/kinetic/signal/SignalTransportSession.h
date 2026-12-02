#pragma once

#include "kinetic/signal/SignalPublication.h"
#include "kinetic/signal/SignalWireCodec.h"

#include <cstdint>

namespace kinetic::signal {

inline constexpr std::uint16_t kSignalSessionProtocolVersion = 1U;

struct SignalSessionOffer final {
  std::uint16_t protocol_version{kSignalSessionProtocolVersion};
  std::uint16_t wire_version{kSignalWireVersion};
  std::uint16_t native_schema{kPublishedSignalSchemaVersion};
  std::uint16_t reserved{};
  std::uint64_t session_id{};
  std::uint64_t transport_generation{};
  std::uint64_t output_epoch{};
  std::uint64_t last_publication_sequence{};
  std::uint64_t last_kinetic_sequence{};
  std::uint32_t checksum{};
};

struct SignalSessionAck final {
  std::uint16_t protocol_version{kSignalSessionProtocolVersion};
  std::uint16_t reserved{};
  std::uint64_t session_id{};
  std::uint64_t transport_generation{};
  std::uint32_t offer_checksum{};
  std::uint32_t checksum{};
};

struct SignalSessionCommit final {
  std::uint16_t protocol_version{kSignalSessionProtocolVersion};
  std::uint16_t reserved{};
  std::uint64_t session_id{};
  std::uint64_t transport_generation{};
  std::uint32_t ack_checksum{};
  std::uint32_t checksum{};
};

enum class SignalSessionState : std::uint8_t {
  Idle = 0,
  AwaitingAck = 1,
  AwaitingCommit = 2,
  CommitPrepared = 3,
  Active = 4,
  Faulted = 5,
};

enum class SignalSessionStatus : std::uint8_t {
  OfferPrepared = 0,
  AckPrepared = 1,
  CommitPrepared = 2,
  Activated = 3,
  Ended = 4,
  InvalidInput = 5,
  InvalidState = 6,
  StaleSession = 7,
  GenerationMismatch = 8,
  ContractMismatch = 9,
  ChecksumMismatch = 10,
  MessageMismatch = 11,
  Faulted = 12,
  Recovered = 13,
};

struct SignalSessionResult final {
  SignalSessionStatus status{SignalSessionStatus::InvalidState};
  SignalSessionState state{SignalSessionState::Idle};
  SignalSessionOffer offer{};
  SignalSessionAck ack{};
  SignalSessionCommit commit{};

  [[nodiscard]] bool active() const noexcept {
    return status == SignalSessionStatus::Activated;
  }
};

struct SignalSessionCounters final {
  std::uint64_t attempts{};
  std::uint64_t offers{};
  std::uint64_t acknowledgements{};
  std::uint64_t commits{};
  std::uint64_t activations{};
  std::uint64_t endings{};
  std::uint64_t rejections{};
  std::uint64_t recoveries{};
};

[[nodiscard]] std::uint32_t
signalSessionChecksum(const SignalSessionOffer &offer) noexcept;
[[nodiscard]] std::uint32_t
signalSessionChecksum(const SignalSessionAck &ack) noexcept;
[[nodiscard]] std::uint32_t
signalSessionChecksum(const SignalSessionCommit &commit) noexcept;

class SignalSessionSender final {
public:
  [[nodiscard]] SignalSessionResult
  prepareOffer(std::uint64_t session_id, std::uint64_t transport_generation,
               std::uint64_t output_epoch,
               std::uint64_t last_publication_sequence,
               std::uint64_t last_kinetic_sequence) noexcept;
  [[nodiscard]] SignalSessionResult
  acceptAck(const SignalSessionAck &ack) noexcept;
  [[nodiscard]] SignalSessionResult confirmCommitDelivered() noexcept;
  [[nodiscard]] SignalSessionResult endQuiescent() noexcept;
  [[nodiscard]] SignalSessionResult recoverQuiescent() noexcept;
  [[nodiscard]] SignalSessionState state() const noexcept { return state_; }
  [[nodiscard]] const SignalSessionOffer &offer() const noexcept {
    return offer_;
  }
  [[nodiscard]] const SignalSessionCounters &counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalSessionResult reject(SignalSessionStatus status) noexcept;
  [[nodiscard]] SignalSessionResult
  result(SignalSessionStatus status) const noexcept;
  SignalSessionOffer offer_{};
  SignalSessionAck ack_{};
  SignalSessionCommit commit_{};
  SignalSessionCounters counters_{};
  std::uint64_t last_session_id_{};
  SignalSessionState state_{SignalSessionState::Idle};
};

class SignalSessionReceiver final {
public:
  [[nodiscard]] SignalSessionResult
  acceptOffer(const SignalSessionOffer &offer,
              std::uint64_t expected_transport_generation) noexcept;
  [[nodiscard]] SignalSessionResult
  acceptCommit(const SignalSessionCommit &commit) noexcept;
  [[nodiscard]] SignalSessionResult endQuiescent() noexcept;
  [[nodiscard]] SignalSessionResult recoverQuiescent() noexcept;
  [[nodiscard]] SignalSessionState state() const noexcept { return state_; }
  [[nodiscard]] const SignalSessionOffer &offer() const noexcept {
    return offer_;
  }
  [[nodiscard]] const SignalSessionCounters &counters() const noexcept {
    return counters_;
  }

private:
  [[nodiscard]] SignalSessionResult reject(SignalSessionStatus status) noexcept;
  [[nodiscard]] SignalSessionResult
  result(SignalSessionStatus status) const noexcept;
  SignalSessionOffer offer_{};
  SignalSessionAck ack_{};
  SignalSessionCommit commit_{};
  SignalSessionCounters counters_{};
  std::uint64_t last_session_id_{};
  SignalSessionState state_{SignalSessionState::Idle};
};

} // namespace kinetic::signal
