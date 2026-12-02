#include "kinetic/signal/SignalTransportSession.h"

#include <cstddef>
#include <limits>

namespace kinetic::signal {
namespace {

constexpr std::uint32_t kFnvOffset = 2166136261U;
constexpr std::uint32_t kFnvPrime = 16777619U;

template <typename Value>
void hashValue(std::uint32_t &hash, Value value) noexcept {
  for (std::size_t index = 0U; index < sizeof(Value); ++index) {
    hash ^= static_cast<std::uint8_t>(value & static_cast<Value>(0xFFU));
    hash *= kFnvPrime;
    value >>= 8U;
  }
}

void increment(std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

bool validSeed(const SignalSessionOffer &offer) noexcept {
  const bool empty = offer.last_publication_sequence == 0U &&
                     offer.last_kinetic_sequence == 0U;
  const bool complete =
      offer.last_publication_sequence != 0U &&
      offer.last_kinetic_sequence != 0U &&
      offer.last_publication_sequence !=
          std::numeric_limits<std::uint64_t>::max() &&
      offer.last_kinetic_sequence != std::numeric_limits<std::uint64_t>::max();
  return offer.session_id != 0U && offer.transport_generation != 0U &&
         offer.output_epoch != 0U && (empty || complete);
}

bool validContract(const SignalSessionOffer &offer) noexcept {
  return offer.protocol_version == kSignalSessionProtocolVersion &&
         offer.wire_version == kSignalWireVersion &&
         offer.native_schema == kPublishedSignalSchemaVersion &&
         offer.reserved == 0U;
}

} // namespace

std::uint32_t signalSessionChecksum(const SignalSessionOffer &offer) noexcept {
  std::uint32_t hash = kFnvOffset;
  hashValue(hash, offer.protocol_version);
  hashValue(hash, offer.wire_version);
  hashValue(hash, offer.native_schema);
  hashValue(hash, offer.reserved);
  hashValue(hash, offer.session_id);
  hashValue(hash, offer.transport_generation);
  hashValue(hash, offer.output_epoch);
  hashValue(hash, offer.last_publication_sequence);
  hashValue(hash, offer.last_kinetic_sequence);
  return hash;
}

std::uint32_t signalSessionChecksum(const SignalSessionAck &ack) noexcept {
  std::uint32_t hash = kFnvOffset;
  hashValue(hash, ack.protocol_version);
  hashValue(hash, ack.reserved);
  hashValue(hash, ack.session_id);
  hashValue(hash, ack.transport_generation);
  hashValue(hash, ack.offer_checksum);
  return hash;
}

std::uint32_t
signalSessionChecksum(const SignalSessionCommit &commit) noexcept {
  std::uint32_t hash = kFnvOffset;
  hashValue(hash, commit.protocol_version);
  hashValue(hash, commit.reserved);
  hashValue(hash, commit.session_id);
  hashValue(hash, commit.transport_generation);
  hashValue(hash, commit.ack_checksum);
  return hash;
}

SignalSessionResult SignalSessionSender::prepareOffer(
    const std::uint64_t session_id, const std::uint64_t transport_generation,
    const std::uint64_t output_epoch,
    const std::uint64_t last_publication_sequence,
    const std::uint64_t last_kinetic_sequence) noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Idle) {
    return reject(SignalSessionStatus::InvalidState);
  }
  SignalSessionOffer candidate{};
  candidate.session_id = session_id;
  candidate.transport_generation = transport_generation;
  candidate.output_epoch = output_epoch;
  candidate.last_publication_sequence = last_publication_sequence;
  candidate.last_kinetic_sequence = last_kinetic_sequence;
  if (!validSeed(candidate)) {
    increment(counters_.rejections);
    return result(SignalSessionStatus::InvalidInput);
  }
  if (session_id <= last_session_id_) {
    increment(counters_.rejections);
    return result(SignalSessionStatus::StaleSession);
  }
  candidate.checksum = signalSessionChecksum(candidate);
  offer_ = candidate;
  ack_ = {};
  commit_ = {};
  state_ = SignalSessionState::AwaitingAck;
  increment(counters_.offers);
  return result(SignalSessionStatus::OfferPrepared);
}

SignalSessionResult
SignalSessionSender::acceptAck(const SignalSessionAck &ack) noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::AwaitingAck) {
    return reject(SignalSessionStatus::InvalidState);
  }
  if (ack.protocol_version != kSignalSessionProtocolVersion ||
      ack.reserved != 0U) {
    return reject(SignalSessionStatus::ContractMismatch);
  }
  if (ack.checksum != signalSessionChecksum(ack)) {
    return reject(SignalSessionStatus::ChecksumMismatch);
  }
  if (ack.session_id != offer_.session_id ||
      ack.transport_generation != offer_.transport_generation ||
      ack.offer_checksum != offer_.checksum) {
    return reject(SignalSessionStatus::MessageMismatch);
  }
  ack_ = ack;
  commit_.session_id = offer_.session_id;
  commit_.transport_generation = offer_.transport_generation;
  commit_.ack_checksum = ack_.checksum;
  commit_.checksum = signalSessionChecksum(commit_);
  state_ = SignalSessionState::CommitPrepared;
  increment(counters_.commits);
  return result(SignalSessionStatus::CommitPrepared);
}

SignalSessionResult SignalSessionSender::confirmCommitDelivered() noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::CommitPrepared) {
    return reject(SignalSessionStatus::InvalidState);
  }
  state_ = SignalSessionState::Active;
  last_session_id_ = offer_.session_id;
  increment(counters_.activations);
  return result(SignalSessionStatus::Activated);
}

SignalSessionResult SignalSessionSender::endQuiescent() noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Active) {
    return reject(SignalSessionStatus::InvalidState);
  }
  state_ = SignalSessionState::Idle;
  offer_ = {};
  ack_ = {};
  commit_ = {};
  increment(counters_.endings);
  return result(SignalSessionStatus::Ended);
}

SignalSessionResult SignalSessionSender::recoverQuiescent() noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Faulted) {
    return result(SignalSessionStatus::InvalidState);
  }
  state_ = SignalSessionState::Idle;
  offer_ = {};
  ack_ = {};
  commit_ = {};
  increment(counters_.recoveries);
  return result(SignalSessionStatus::Recovered);
}

SignalSessionResult
SignalSessionSender::reject(const SignalSessionStatus status) noexcept {
  state_ = SignalSessionState::Faulted;
  increment(counters_.rejections);
  return result(status);
}

SignalSessionResult
SignalSessionSender::result(const SignalSessionStatus status) const noexcept {
  return {status, state_, offer_, ack_, commit_};
}

SignalSessionResult SignalSessionReceiver::acceptOffer(
    const SignalSessionOffer &offer,
    const std::uint64_t expected_transport_generation) noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Idle) {
    return reject(SignalSessionStatus::InvalidState);
  }
  if (!validContract(offer)) {
    return reject(SignalSessionStatus::ContractMismatch);
  }
  if (!validSeed(offer)) {
    return reject(SignalSessionStatus::InvalidInput);
  }
  if (offer.checksum != signalSessionChecksum(offer)) {
    return reject(SignalSessionStatus::ChecksumMismatch);
  }
  if (offer.session_id <= last_session_id_) {
    return reject(SignalSessionStatus::StaleSession);
  }
  if (expected_transport_generation == 0U ||
      offer.transport_generation != expected_transport_generation) {
    return reject(SignalSessionStatus::GenerationMismatch);
  }
  offer_ = offer;
  ack_.session_id = offer.session_id;
  ack_.transport_generation = offer.transport_generation;
  ack_.offer_checksum = offer.checksum;
  ack_.checksum = signalSessionChecksum(ack_);
  commit_ = {};
  state_ = SignalSessionState::AwaitingCommit;
  increment(counters_.acknowledgements);
  return result(SignalSessionStatus::AckPrepared);
}

SignalSessionResult SignalSessionReceiver::acceptCommit(
    const SignalSessionCommit &commit) noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::AwaitingCommit) {
    return reject(SignalSessionStatus::InvalidState);
  }
  if (commit.protocol_version != kSignalSessionProtocolVersion ||
      commit.reserved != 0U) {
    return reject(SignalSessionStatus::ContractMismatch);
  }
  if (commit.checksum != signalSessionChecksum(commit)) {
    return reject(SignalSessionStatus::ChecksumMismatch);
  }
  if (commit.session_id != offer_.session_id ||
      commit.transport_generation != offer_.transport_generation ||
      commit.ack_checksum != ack_.checksum) {
    return reject(SignalSessionStatus::MessageMismatch);
  }
  commit_ = commit;
  state_ = SignalSessionState::Active;
  last_session_id_ = offer_.session_id;
  increment(counters_.commits);
  increment(counters_.activations);
  return result(SignalSessionStatus::Activated);
}

SignalSessionResult SignalSessionReceiver::endQuiescent() noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Active) {
    return reject(SignalSessionStatus::InvalidState);
  }
  state_ = SignalSessionState::Idle;
  offer_ = {};
  ack_ = {};
  commit_ = {};
  increment(counters_.endings);
  return result(SignalSessionStatus::Ended);
}

SignalSessionResult SignalSessionReceiver::recoverQuiescent() noexcept {
  increment(counters_.attempts);
  if (state_ != SignalSessionState::Faulted) {
    return result(SignalSessionStatus::InvalidState);
  }
  state_ = SignalSessionState::Idle;
  offer_ = {};
  ack_ = {};
  commit_ = {};
  increment(counters_.recoveries);
  return result(SignalSessionStatus::Recovered);
}

SignalSessionResult
SignalSessionReceiver::reject(const SignalSessionStatus status) noexcept {
  state_ = SignalSessionState::Faulted;
  increment(counters_.rejections);
  return result(status);
}

SignalSessionResult
SignalSessionReceiver::result(const SignalSessionStatus status) const noexcept {
  return {status, state_, offer_, ack_, commit_};
}

} // namespace kinetic::signal
