#pragma once

#include "kinetic/features/MultiHorizonPressure.h"
#include "kinetic/signal/PressureSignal.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kinetic::signal {

inline constexpr std::uint32_t kPublishedSignalMagic = 0x4B534947U;
inline constexpr std::uint16_t kPublishedSignalSchemaVersion = 2U;
inline constexpr std::uint32_t kPublishedSignalFlagValid = 1U << 0U;
inline constexpr std::uint32_t kPublishedSignalFlagPressureClipped = 1U << 1U;
inline constexpr std::uint32_t kPublishedSignalFlagRegimeChanged = 1U << 2U;
inline constexpr std::uint32_t kPublishedSignalFlagQualified = 1U << 3U;

struct alignas(64) PublishedSignalRecord final {
  std::uint32_t magic{kPublishedSignalMagic};
  std::uint16_t schema_version{kPublishedSignalSchemaVersion};
  std::uint8_t valid{};
  std::uint8_t regime{};
  std::uint64_t publication_sequence{};
  std::uint64_t kinetic_sequence{};
  std::uint64_t signal_plan_generation{};
  std::uint64_t pressure_plan_generation{};
  std::uint64_t ofi_plan_generation{};
  std::uint64_t evaluation_timestamp_ns{};
  float score{};
  float confidence{};
  float pressure{};
  float raw_pressure{};
  std::uint32_t flags{};
  std::uint32_t payload_checksum{};
  std::uint64_t output_epoch{};
  std::array<std::byte, 40U> reserved{};
};

static_assert(sizeof(PublishedSignalRecord) == 128U);
static_assert(alignof(PublishedSignalRecord) == 64U);
static_assert(std::is_standard_layout_v<PublishedSignalRecord>);
static_assert(std::is_trivially_copyable_v<PublishedSignalRecord>);
static_assert(offsetof(PublishedSignalRecord, publication_sequence) == 8U);
static_assert(offsetof(PublishedSignalRecord, score) == 56U);
static_assert(offsetof(PublishedSignalRecord, flags) == 72U);
static_assert(offsetof(PublishedSignalRecord, output_epoch) == 80U);
static_assert(offsetof(PublishedSignalRecord, reserved) == 88U);

struct SignalPublicationInput final {
  PressureSignalResult signal{};
  features::MultiHorizonPressureResult pressure{};
  std::uint64_t qualified_signal_generation{};
  std::uint64_t qualified_pressure_generation{};
  std::uint64_t qualified_ofi_generation{};
  std::uint64_t evaluation_timestamp_ns{};
  bool publishable_ready{false};
};

enum class SignalPublicationStatus : std::uint8_t {
  Published = 0,
  NotReady = 1,
  InvalidInput = 2,
  GenerationMismatch = 3,
  SequenceRegression = 4,
  TimeRegression = 5,
  NonFiniteValue = 6,
  SequenceExhausted = 7,
};

struct SignalPublicationResult final {
  SignalPublicationStatus status{SignalPublicationStatus::InvalidInput};
  PublishedSignalRecord record{};

  [[nodiscard]] bool published() const noexcept {
    return status == SignalPublicationStatus::Published;
  }
};

class SignalPublisher final {
public:
  [[nodiscard]] SignalPublicationResult
  publish(const SignalPublicationInput &input) noexcept;

  [[nodiscard]] SignalPublicationStatus
  preflight(std::uint64_t kinetic_sequence,
            std::uint64_t evaluation_timestamp_ns) const noexcept;

  [[nodiscard]] static std::uint32_t
  checksum(const PublishedSignalRecord &record) noexcept;
  [[nodiscard]] static bool
  verify(const PublishedSignalRecord &record) noexcept;

  [[nodiscard]] std::uint64_t publicationSequence() const noexcept {
    return publication_sequence_;
  }
  [[nodiscard]] std::uint64_t lastKineticSequence() const noexcept {
    return has_publication_ ? last_kinetic_sequence_ : 0U;
  }
  [[nodiscard]] std::uint64_t lastTimestampNs() const noexcept {
    return has_publication_ ? last_timestamp_ns_ : 0U;
  }
  [[nodiscard]] std::uint64_t outputEpoch() const noexcept {
    return output_epoch_;
  }
  [[nodiscard]] bool canAdvanceOutputEpoch() const noexcept;
  [[nodiscard]] bool advanceOutputEpochQuiescent() noexcept;

  void reset() noexcept;

private:
  std::uint64_t publication_sequence_{};
  std::uint64_t last_kinetic_sequence_{};
  std::uint64_t last_timestamp_ns_{};
  std::uint64_t output_epoch_{1U};
  bool has_publication_{false};
};

} // namespace kinetic::signal
