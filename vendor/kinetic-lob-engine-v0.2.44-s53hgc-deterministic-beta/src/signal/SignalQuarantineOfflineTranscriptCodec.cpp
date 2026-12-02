#include "kinetic/signal/SignalQuarantineOfflineTranscriptCodec.h"

namespace kinetic::signal {
namespace {

constexpr std::uint64_t kFnvOffset = 14'695'981'039'346'656'037ULL;
constexpr std::uint64_t kFnvPrime = 1'099'511'628'211ULL;
constexpr std::size_t kWireChecksumOffset = 104U;

void putU16(std::byte *output, const std::uint16_t value) noexcept {
  output[0U] = static_cast<std::byte>(value & 0xFFU);
  output[1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void putU32(std::byte *output, const std::uint32_t value) noexcept {
  for (std::size_t index = 0U; index < 4U; ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

void putU64(std::byte *output, const std::uint64_t value) noexcept {
  for (std::size_t index = 0U; index < 8U; ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

[[nodiscard]] std::uint16_t getU16(const std::byte *input) noexcept {
  return static_cast<std::uint16_t>(
      std::to_integer<std::uint8_t>(input[0U]) |
      (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[1U]))
       << 8U));
}

[[nodiscard]] std::uint32_t getU32(const std::byte *input) noexcept {
  std::uint32_t value = 0U;
  for (std::size_t index = 0U; index < 4U; ++index) {
    value |=
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return value;
}

[[nodiscard]] std::uint64_t getU64(const std::byte *input) noexcept {
  std::uint64_t value = 0U;
  for (std::size_t index = 0U; index < 8U; ++index) {
    value |=
        static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return value;
}

void hashBytes(std::uint64_t &hash,
               const std::span<const std::byte> bytes) noexcept {
  for (const std::byte byte : bytes) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= kFnvPrime;
  }
}

[[nodiscard]] std::uint64_t
wireChecksum(const std::span<const std::byte> bytes) noexcept {
  std::uint64_t hash = kFnvOffset;
  hashBytes(hash, bytes.first(kWireChecksumOffset));
  hashBytes(hash, bytes.subspan(kSignalQuarantineOfflineTranscriptHeaderBytes));
  return hash;
}

void encodeEntry(const SignalQuarantineOfflineReplayTranscriptEntry &entry,
                 std::byte *output) noexcept {
  putU64(output, entry.execution_sequence);
  putU64(output + 8U, entry.authorization_sequence);
  putU64(output + 16U, entry.authorization_checksum);
  putU64(output + 24U, entry.command_id);
  putU64(output + 32U, entry.candidate_sequence);
  putU64(output + 40U, entry.candidate_checksum);
  putU64(output + 48U, entry.outcome_checksum);
  putU64(output + 56U, entry.prior_chain_checksum);
  putU64(output + 64U, entry.chain_checksum);
}

[[nodiscard]] SignalQuarantineOfflineReplayTranscriptEntry
decodeEntry(const std::byte *input) noexcept {
  return {getU64(input),       getU64(input + 8U),  getU64(input + 16U),
          getU64(input + 24U), getU64(input + 32U), getU64(input + 40U),
          getU64(input + 48U), getU64(input + 56U), getU64(input + 64U)};
}

} // namespace

bool validateSignalQuarantineOfflineTranscriptArtifact(
    const SignalQuarantineOfflineTranscriptArtifact &artifact) noexcept {
  if (!validateSignalQuarantineOfflineReplayTranscriptSummary(
          artifact.summary) ||
      artifact.entry_count == 0U ||
      artifact.entry_count != artifact.summary.accepted_entries ||
      artifact.maximum_entries == 0U ||
      artifact.maximum_entries >
          kSignalQuarantineOfflineReplayTranscriptCapacity ||
      artifact.entry_count > artifact.maximum_entries ||
      artifact.session_config_checksum == 0U || artifact.wire_checksum == 0U) {
    return false;
  }
  const SignalQuarantineOfflineReplaySessionConfig config =
      makeSignalQuarantineOfflineReplaySessionConfig(
          artifact.summary.generation, artifact.summary.session_id,
          artifact.summary.target_run_id, artifact.maximum_entries);
  if (config.checksum != artifact.session_config_checksum) {
    return false;
  }

  for (std::size_t index = 0U; index < artifact.entry_count; ++index) {
    const auto &entry = artifact.entries[index];
    if (!validateSignalQuarantineOfflineReplayTranscriptEntry(entry) ||
        entry.execution_sequence != index + 1U ||
        entry.prior_chain_checksum !=
            (index == 0U ? artifact.session_config_checksum
                         : artifact.entries[index - 1U].chain_checksum)) {
      return false;
    }
    if (index != 0U &&
        (entry.authorization_sequence <=
             artifact.entries[index - 1U].authorization_sequence ||
         entry.command_id <= artifact.entries[index - 1U].command_id ||
         entry.candidate_sequence <=
             artifact.entries[index - 1U].candidate_sequence)) {
      return false;
    }
  }
  const auto &first = artifact.entries[0U];
  const auto &last = artifact.entries[artifact.entry_count - 1U];
  return artifact.summary.first_authorization_sequence ==
             first.authorization_sequence &&
         artifact.summary.last_authorization_sequence ==
             last.authorization_sequence &&
         artifact.summary.first_candidate_sequence ==
             first.candidate_sequence &&
         artifact.summary.last_candidate_sequence == last.candidate_sequence &&
         artifact.summary.rolling_checksum == last.chain_checksum;
}

SignalQuarantineOfflineTranscriptCodecResult
encodeSignalQuarantineOfflineTranscript(
    const SignalQuarantineOfflineReplaySession &session,
    SignalQuarantineOfflineTranscriptFrame &output) noexcept {
  output.fill(std::byte{0});
  if (session.state() != SignalQuarantineOfflineReplaySessionState::Sealed ||
      !validateSignalQuarantineOfflineReplaySessionConfig(session.config()) ||
      !validateSignalQuarantineOfflineReplayTranscriptSummary(
          session.summary()) ||
      session.size() != session.summary().accepted_entries) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::SessionRejected};
  }

  putU32(output.data(), kSignalQuarantineOfflineTranscriptWireMagic);
  putU16(output.data() + 4U, kSignalQuarantineOfflineTranscriptWireVersion);
  putU16(output.data() + 6U,
         static_cast<std::uint16_t>(
             kSignalQuarantineOfflineTranscriptHeaderBytes));
  putU16(output.data() + 8U, static_cast<std::uint16_t>(
                                 kSignalQuarantineOfflineTranscriptEntryBytes));
  putU32(output.data() + 12U, static_cast<std::uint32_t>(session.size()));
  putU64(output.data() + 16U, session.summary().generation);
  putU64(output.data() + 24U, session.summary().session_id);
  putU64(output.data() + 32U, session.summary().target_run_id);
  putU32(output.data() + 40U, session.config().maximum_entries);
  putU64(output.data() + 48U, session.config().checksum);
  putU64(output.data() + 56U, session.summary().first_authorization_sequence);
  putU64(output.data() + 64U, session.summary().last_authorization_sequence);
  putU64(output.data() + 72U, session.summary().first_candidate_sequence);
  putU64(output.data() + 80U, session.summary().last_candidate_sequence);
  putU64(output.data() + 88U, session.summary().rolling_checksum);
  putU64(output.data() + 96U, session.summary().checksum);
  for (std::size_t index = 0U; index < session.size(); ++index) {
    const auto *entry = session.entry(index);
    if (entry == nullptr) {
      output.fill(std::byte{0});
      return {SignalQuarantineOfflineTranscriptCodecStatus::SessionRejected};
    }
    encodeEntry(*entry,
                output.data() + kSignalQuarantineOfflineTranscriptHeaderBytes +
                    index * kSignalQuarantineOfflineTranscriptEntryBytes);
  }
  const std::size_t total_bytes =
      kSignalQuarantineOfflineTranscriptHeaderBytes +
      session.size() * kSignalQuarantineOfflineTranscriptEntryBytes;
  const std::uint64_t checksum =
      wireChecksum(std::span<const std::byte>(output.data(), total_bytes));
  putU64(output.data() + kWireChecksumOffset, checksum);
  return {SignalQuarantineOfflineTranscriptCodecStatus::Valid, total_bytes,
          session.size(), checksum};
}

SignalQuarantineOfflineTranscriptCodecResult
decodeSignalQuarantineOfflineTranscript(
    const std::span<const std::byte> input,
    SignalQuarantineOfflineTranscriptArtifact &output) noexcept {
  if (input.size() < kSignalQuarantineOfflineTranscriptHeaderBytes) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::BufferTooSmall,
            input.size()};
  }
  if (getU32(input.data()) != kSignalQuarantineOfflineTranscriptWireMagic) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::InvalidMagic,
            input.size()};
  }
  if (getU16(input.data() + 4U) !=
      kSignalQuarantineOfflineTranscriptWireVersion) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::InvalidVersion,
            input.size()};
  }
  if (getU16(input.data() + 6U) !=
          kSignalQuarantineOfflineTranscriptHeaderBytes ||
      getU16(input.data() + 10U) != 0U || getU32(input.data() + 44U) != 0U) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::InvalidHeader,
            input.size()};
  }
  if (getU16(input.data() + 8U) !=
      kSignalQuarantineOfflineTranscriptEntryBytes) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::InvalidEntrySize,
            input.size()};
  }
  const std::uint32_t count = getU32(input.data() + 12U);
  if (count == 0U || count > kSignalQuarantineOfflineReplayTranscriptCapacity) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::CountOutOfRange,
            input.size(), count};
  }
  const std::size_t expected_bytes =
      kSignalQuarantineOfflineTranscriptHeaderBytes +
      static_cast<std::size_t>(count) *
          kSignalQuarantineOfflineTranscriptEntryBytes;
  if (input.size() != expected_bytes) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::SizeMismatch,
            input.size(), count};
  }
  const std::uint64_t expected_checksum = getU64(input.data() + 104U);
  if (expected_checksum == 0U || wireChecksum(input) != expected_checksum) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::ChecksumMismatch,
            input.size(), count};
  }

  SignalQuarantineOfflineTranscriptArtifact decoded{};
  decoded.entry_count = count;
  decoded.summary.accepted_entries = count;
  decoded.summary.generation = getU64(input.data() + 16U);
  decoded.summary.session_id = getU64(input.data() + 24U);
  decoded.summary.target_run_id = getU64(input.data() + 32U);
  decoded.maximum_entries = getU32(input.data() + 40U);
  decoded.session_config_checksum = getU64(input.data() + 48U);
  decoded.summary.first_authorization_sequence = getU64(input.data() + 56U);
  decoded.summary.last_authorization_sequence = getU64(input.data() + 64U);
  decoded.summary.first_candidate_sequence = getU64(input.data() + 72U);
  decoded.summary.last_candidate_sequence = getU64(input.data() + 80U);
  decoded.summary.rolling_checksum = getU64(input.data() + 88U);
  decoded.summary.checksum = getU64(input.data() + 96U);
  decoded.wire_checksum = expected_checksum;
  for (std::size_t index = 0U; index < count; ++index) {
    decoded.entries[index] = decodeEntry(
        input.data() + kSignalQuarantineOfflineTranscriptHeaderBytes +
        index * kSignalQuarantineOfflineTranscriptEntryBytes);
  }
  if (!validateSignalQuarantineOfflineTranscriptArtifact(decoded)) {
    return {SignalQuarantineOfflineTranscriptCodecStatus::ArtifactRejected,
            input.size(), count, expected_checksum};
  }
  output = decoded;
  return {SignalQuarantineOfflineTranscriptCodecStatus::Valid, input.size(),
          count, expected_checksum};
}

} // namespace kinetic::signal
