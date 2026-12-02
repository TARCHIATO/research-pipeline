#include "kinetic/signal/SignalQuarantineOfflineReplaySession.h"

#include <limits>

namespace kinetic::signal {
namespace {

constexpr std::uint64_t kFnvOffset = 14'695'981'039'346'656'037ULL;
constexpr std::uint64_t kFnvPrime = 1'099'511'628'211ULL;

template <typename Value>
void hashValue(std::uint64_t &hash, const Value value) noexcept {
  for (std::size_t index = 0U; index < sizeof(Value); ++index) {
    hash ^= static_cast<std::uint8_t>(
        (static_cast<std::uint64_t>(value) >> (index * 8U)) & 0xFFU);
    hash *= kFnvPrime;
  }
}

} // namespace

SignalQuarantineOfflineReplaySessionConfig
makeSignalQuarantineOfflineReplaySessionConfig(
    const std::uint64_t generation, const std::uint64_t session_id,
    const std::uint64_t target_run_id,
    const std::uint32_t maximum_entries) noexcept {
  SignalQuarantineOfflineReplaySessionConfig config{};
  config.generation = generation;
  config.session_id = session_id;
  config.target_run_id = target_run_id;
  config.maximum_entries = maximum_entries;
  config.checksum = signalQuarantineOfflineReplaySessionConfigChecksum(config);
  return config;
}

std::uint64_t signalQuarantineOfflineReplaySessionConfigChecksum(
    const SignalQuarantineOfflineReplaySessionConfig &config) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, config.generation);
  hashValue(hash, config.session_id);
  hashValue(hash, config.target_run_id);
  hashValue(hash, config.maximum_entries);
  hashValue(hash, config.reserved);
  return hash;
}

bool validateSignalQuarantineOfflineReplaySessionConfig(
    const SignalQuarantineOfflineReplaySessionConfig &config) noexcept {
  return config.generation != 0U && config.session_id != 0U &&
         config.target_run_id != 0U && config.maximum_entries != 0U &&
         config.maximum_entries <=
             kSignalQuarantineOfflineReplayTranscriptCapacity &&
         config.reserved == 0U && config.checksum != 0U &&
         config.checksum ==
             signalQuarantineOfflineReplaySessionConfigChecksum(config);
}

std::uint64_t signalQuarantineOfflineReplayTranscriptEntryChecksum(
    const SignalQuarantineOfflineReplayTranscriptEntry &entry) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, entry.execution_sequence);
  hashValue(hash, entry.authorization_sequence);
  hashValue(hash, entry.authorization_checksum);
  hashValue(hash, entry.command_id);
  hashValue(hash, entry.candidate_sequence);
  hashValue(hash, entry.candidate_checksum);
  hashValue(hash, entry.outcome_checksum);
  hashValue(hash, entry.prior_chain_checksum);
  return hash;
}

bool validateSignalQuarantineOfflineReplayTranscriptEntry(
    const SignalQuarantineOfflineReplayTranscriptEntry &entry) noexcept {
  return entry.execution_sequence != 0U && entry.authorization_sequence != 0U &&
         entry.authorization_checksum != 0U && entry.command_id != 0U &&
         entry.candidate_sequence != 0U && entry.candidate_checksum != 0U &&
         entry.outcome_checksum != 0U && entry.chain_checksum != 0U &&
         entry.chain_checksum ==
             signalQuarantineOfflineReplayTranscriptEntryChecksum(entry);
}

std::uint64_t signalQuarantineOfflineReplayTranscriptSummaryChecksum(
    const SignalQuarantineOfflineReplayTranscriptSummary &summary) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashValue(hash, summary.version);
  hashValue(hash, summary.reserved);
  hashValue(hash, summary.accepted_entries);
  hashValue(hash, summary.generation);
  hashValue(hash, summary.session_id);
  hashValue(hash, summary.target_run_id);
  hashValue(hash, summary.first_authorization_sequence);
  hashValue(hash, summary.last_authorization_sequence);
  hashValue(hash, summary.first_candidate_sequence);
  hashValue(hash, summary.last_candidate_sequence);
  hashValue(hash, summary.rolling_checksum);
  return hash;
}

bool validateSignalQuarantineOfflineReplayTranscriptSummary(
    const SignalQuarantineOfflineReplayTranscriptSummary &summary) noexcept {
  return summary.version == kSignalQuarantineOfflineReplaySessionVersion &&
         summary.reserved == 0U && summary.accepted_entries != 0U &&
         summary.accepted_entries <=
             kSignalQuarantineOfflineReplayTranscriptCapacity &&
         summary.generation != 0U && summary.session_id != 0U &&
         summary.target_run_id != 0U &&
         summary.first_authorization_sequence != 0U &&
         summary.last_authorization_sequence >=
             summary.first_authorization_sequence &&
         summary.first_candidate_sequence != 0U &&
         summary.last_candidate_sequence >= summary.first_candidate_sequence &&
         summary.rolling_checksum != 0U && summary.checksum != 0U &&
         summary.checksum ==
             signalQuarantineOfflineReplayTranscriptSummaryChecksum(summary);
}

SignalQuarantineOfflineReplaySessionResult
SignalQuarantineOfflineReplaySession::activateQuiescent(
    const SignalQuarantineOfflineReplaySessionConfig &config) noexcept {
  saturatingIncrement(counters_.activation_attempts);
  if (!validateSignalQuarantineOfflineReplaySessionConfig(config)) {
    return result(SignalQuarantineOfflineReplaySessionStatus::InvalidConfig);
  }
  if (state_ == SignalQuarantineOfflineReplaySessionState::Active) {
    return result(SignalQuarantineOfflineReplaySessionStatus::SessionActive);
  }
  if (state_ != SignalQuarantineOfflineReplaySessionState::Unconfigured &&
      config.generation <= config_.generation) {
    return result(
        SignalQuarantineOfflineReplaySessionStatus::GenerationRejected);
  }
  if (state_ != SignalQuarantineOfflineReplaySessionState::Unconfigured &&
      config.session_id <= config_.session_id) {
    return result(
        SignalQuarantineOfflineReplaySessionStatus::SessionIdRejected);
  }

  config_ = config;
  entries_.fill({});
  summary_ = {};
  size_ = 0U;
  last_authorization_sequence_ = 0U;
  last_command_id_ = 0U;
  last_candidate_sequence_ = 0U;
  state_ = SignalQuarantineOfflineReplaySessionState::Active;
  saturatingIncrement(counters_.activations);
  return result(SignalQuarantineOfflineReplaySessionStatus::Activated);
}

SignalQuarantineOfflineReplaySessionResult
SignalQuarantineOfflineReplaySession::execute(
    const SignalQuarantineReplayPolicy &policy,
    const SignalQuarantineReplayCandidate &candidate,
    const SignalQuarantineReplayAuthorization &authorization,
    const SignalQuarantineReplayPermit &permit) noexcept {
  saturatingIncrement(counters_.execution_attempts);
  if (state_ != SignalQuarantineOfflineReplaySessionState::Active) {
    saturatingIncrement(counters_.execution_rejections);
    return result(SignalQuarantineOfflineReplaySessionStatus::NotActive);
  }
  if (authorization.target_run_id != config_.target_run_id ||
      permit.target_run_id != config_.target_run_id) {
    saturatingIncrement(counters_.execution_rejections);
    return result(
        SignalQuarantineOfflineReplaySessionStatus::RunIdentityMismatch);
  }
  if (authorization.authorization_sequence <= last_authorization_sequence_) {
    saturatingIncrement(counters_.execution_rejections);
    saturatingIncrement(counters_.duplicate_or_regression_rejections);
    return result(
        SignalQuarantineOfflineReplaySessionStatus::AuthorizationRegression);
  }
  if (authorization.command_id <= last_command_id_) {
    saturatingIncrement(counters_.execution_rejections);
    saturatingIncrement(counters_.duplicate_or_regression_rejections);
    return result(
        SignalQuarantineOfflineReplaySessionStatus::CommandRegression);
  }
  if (candidate.candidate_sequence <= last_candidate_sequence_) {
    saturatingIncrement(counters_.execution_rejections);
    saturatingIncrement(counters_.duplicate_or_regression_rejections);
    return result(
        SignalQuarantineOfflineReplaySessionStatus::CandidateRegression);
  }
  if (size_ >= config_.maximum_entries) {
    saturatingIncrement(counters_.execution_rejections);
    saturatingIncrement(counters_.full_rejections);
    return result(SignalQuarantineOfflineReplaySessionStatus::TranscriptFull);
  }

  const SignalQuarantineOfflineReplayResult replay =
      runSignalQuarantineOfflineReplay(config_.target_run_id, policy, candidate,
                                       authorization, permit);
  if (!replay.completed()) {
    saturatingIncrement(counters_.execution_rejections);
    return result(SignalQuarantineOfflineReplaySessionStatus::ReplayRejected,
                  replay.status);
  }

  SignalQuarantineOfflineReplayTranscriptEntry transcript_entry{};
  transcript_entry.execution_sequence = size_ + 1U;
  transcript_entry.authorization_sequence =
      authorization.authorization_sequence;
  transcript_entry.authorization_checksum = authorization.checksum;
  transcript_entry.command_id = authorization.command_id;
  transcript_entry.candidate_sequence = candidate.candidate_sequence;
  transcript_entry.candidate_checksum = candidate.checksum;
  transcript_entry.outcome_checksum = replay.outcome.checksum;
  transcript_entry.prior_chain_checksum =
      size_ == 0U ? config_.checksum : entries_[size_ - 1U].chain_checksum;
  transcript_entry.chain_checksum =
      signalQuarantineOfflineReplayTranscriptEntryChecksum(transcript_entry);
  if (!validateSignalQuarantineOfflineReplayTranscriptEntry(transcript_entry)) {
    saturatingIncrement(counters_.execution_rejections);
    return result(SignalQuarantineOfflineReplaySessionStatus::ReplayRejected,
                  SignalQuarantineOfflineReplayStatus::DecodeRejected);
  }

  entries_[size_] = transcript_entry;
  ++size_;
  last_authorization_sequence_ = authorization.authorization_sequence;
  last_command_id_ = authorization.command_id;
  last_candidate_sequence_ = candidate.candidate_sequence;
  saturatingIncrement(counters_.executions);
  return result(SignalQuarantineOfflineReplaySessionStatus::Executed,
                replay.status, replay.outcome, transcript_entry);
}

SignalQuarantineOfflineReplaySessionResult
SignalQuarantineOfflineReplaySession::seal() noexcept {
  saturatingIncrement(counters_.seal_attempts);
  if (state_ != SignalQuarantineOfflineReplaySessionState::Active) {
    return result(SignalQuarantineOfflineReplaySessionStatus::NotActive);
  }
  if (size_ == 0U) {
    return result(SignalQuarantineOfflineReplaySessionStatus::EmptyTranscript);
  }

  SignalQuarantineOfflineReplayTranscriptSummary summary{};
  summary.accepted_entries = static_cast<std::uint32_t>(size_);
  summary.generation = config_.generation;
  summary.session_id = config_.session_id;
  summary.target_run_id = config_.target_run_id;
  summary.first_authorization_sequence = entries_[0U].authorization_sequence;
  summary.last_authorization_sequence =
      entries_[size_ - 1U].authorization_sequence;
  summary.first_candidate_sequence = entries_[0U].candidate_sequence;
  summary.last_candidate_sequence = entries_[size_ - 1U].candidate_sequence;
  summary.rolling_checksum = entries_[size_ - 1U].chain_checksum;
  summary.checksum =
      signalQuarantineOfflineReplayTranscriptSummaryChecksum(summary);
  if (!validateSignalQuarantineOfflineReplayTranscriptSummary(summary)) {
    return result(SignalQuarantineOfflineReplaySessionStatus::NotActive);
  }

  summary_ = summary;
  state_ = SignalQuarantineOfflineReplaySessionState::Sealed;
  saturatingIncrement(counters_.seals);
  return result(SignalQuarantineOfflineReplaySessionStatus::Sealed,
                SignalQuarantineOfflineReplayStatus::Completed, {}, {},
                summary_);
}

const SignalQuarantineOfflineReplayTranscriptEntry *
SignalQuarantineOfflineReplaySession::entry(
    const std::size_t index) const noexcept {
  return index < size_ ? &entries_[index] : nullptr;
}

SignalQuarantineOfflineReplaySessionResult
SignalQuarantineOfflineReplaySession::result(
    const SignalQuarantineOfflineReplaySessionStatus status,
    const SignalQuarantineOfflineReplayStatus replay_status,
    const SignalQuarantineOfflineReplayOutcome &outcome,
    const SignalQuarantineOfflineReplayTranscriptEntry &entry,
    const SignalQuarantineOfflineReplayTranscriptSummary &summary)
    const noexcept {
  return {status, replay_status, outcome, entry, summary};
}

void SignalQuarantineOfflineReplaySession::saturatingIncrement(
    std::uint64_t &value) noexcept {
  if (value != std::numeric_limits<std::uint64_t>::max()) {
    ++value;
  }
}

} // namespace kinetic::signal
