#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/PersistenceBoundaryObserver.h"
#include "lob/domain/SourceContext.h"
#include "utils/Sha256.h"

namespace core::journal {

enum class JournalSegmentState : std::uint8_t {
    Sealed = 1,
    Active = 2,
};

struct JournalSegmentDescriptor final {
    std::uint64_t segment_id = 0;
    JournalSegmentState state = JournalSegmentState::Active;
    std::uint64_t committed_bytes = 0;
    std::uint64_t event_count = 0;
    std::optional<std::uint64_t> first_journal_sequence;
    std::optional<std::uint64_t> last_journal_sequence;
    std::optional<lob::domain::SourceIdentity> source;
    lob::utils::Sha256::Digest content_digest{};
    lob::utils::Sha256::Digest previous_segment_digest{};

    [[nodiscard]] friend bool operator==(
        const JournalSegmentDescriptor&,
        const JournalSegmentDescriptor&) = default;
};

struct JournalSegmentCatalog final {
    std::uint64_t generation = 0;
    std::vector<JournalSegmentDescriptor> segments;

    [[nodiscard]] friend bool operator==(
        const JournalSegmentCatalog&, const JournalSegmentCatalog&) = default;
};

struct JournalSegmentCatalogLimits final {
    std::uint32_t maximum_segments = 4096;
    std::uint64_t maximum_catalog_bytes = UINT64_C(1) << 20;
};

enum class JournalSegmentCatalogError : std::uint8_t {
    None,
    Truncated,
    UnsupportedFormat,
    InvalidStructure,
    LimitExceeded,
    DigestMismatch,
    ContinuityViolation,
    TrailingBytes,
};

struct JournalSegmentCatalogDecodeResult final {
    std::optional<JournalSegmentCatalog> catalog;
    JournalSegmentCatalogError error = JournalSegmentCatalogError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return catalog.has_value();
    }
};

struct JournalSegmentCatalogIdentity final {
    JournalSegmentCatalog catalog;
    lob::utils::Sha256::Digest artifact_digest{};

    [[nodiscard]] friend bool operator==(
        const JournalSegmentCatalogIdentity&,
        const JournalSegmentCatalogIdentity&) = default;
};

class JournalSegmentCatalogCodec final {
public:
    static constexpr std::uint32_t format_version = 1;
    static constexpr std::size_t header_size = 48;
    static constexpr std::size_t descriptor_size = 136;
    static constexpr std::size_t footer_size = 32;

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode(
        const JournalSegmentCatalog& catalog,
        const JournalSegmentCatalogLimits& limits = {});

    [[nodiscard]] static JournalSegmentCatalogDecodeResult decode(
        std::span<const std::uint8_t> bytes,
        const JournalSegmentCatalogLimits& limits = {}) noexcept;

    [[nodiscard]] static std::optional<lob::utils::Sha256::Digest>
    artifact_digest(const JournalSegmentCatalog& catalog,
                    const JournalSegmentCatalogLimits& limits = {});
};

// Crash-safe retained-file publisher for the isolated catalog. Runtime journal
// rotation does not consume this file yet.
class JournalSegmentCatalogFile final {
public:
    static constexpr std::size_t maximum_retention_count = 64;

    [[nodiscard]] static bool write(
        const std::string& path, const JournalSegmentCatalog& catalog,
        std::size_t retention_count = 2,
        core::IPersistenceBoundaryObserver* boundary_observer = nullptr,
        const JournalSegmentCatalogLimits& limits = {});

    [[nodiscard]] static std::optional<JournalSegmentCatalog> restore(
        const std::string& path,
        const JournalSegmentCatalogLimits& limits = {});

    [[nodiscard]] static std::optional<JournalSegmentCatalogIdentity>
    restore_identity(const std::string& path,
                     const JournalSegmentCatalogLimits& limits = {});
};

}  // namespace core::journal
