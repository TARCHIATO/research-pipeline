#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/PersistenceBoundaryObserver.h"
#include "lob/domain/SourceContext.h"
#include "utils/Sha256.h"

namespace core {

struct SegmentCatalogBinding final {
    std::uint64_t generation = 0;
    std::uint64_t checkpoint_segment_id = 0;
    lob::utils::Sha256::Digest artifact_digest{};

    [[nodiscard]] friend bool operator==(
        const SegmentCatalogBinding&, const SegmentCatalogBinding&) = default;
};

struct PersistenceManifest final {
    std::uint64_t snapshot_journal_sequence = 0;
    std::uint64_t next_journal_sequence = 0;
    std::uint64_t journal_committed_bytes = 0;
    lob::domain::SourceIdentity source{};
    lob::utils::Sha256::Digest snapshot_artifact_digest{};
    lob::utils::Sha256::Digest journal_prefix_digest{};
    std::optional<SegmentCatalogBinding> segment_catalog;

    [[nodiscard]] friend bool operator==(
        const PersistenceManifest&, const PersistenceManifest&) = default;
};

// Fixed-size portable binding between one complete snapshot and the exact
// committed journal prefix from which sequence continuation is authorized.
class PersistenceManifestFile final {
public:
    // Format 1 remains the exact single-journal representation written when
    // segment_catalog is absent.
    static constexpr std::uint32_t format_version = 1;
    static constexpr std::size_t prefix_size = 128;
    static constexpr std::size_t file_size = 160;
    static constexpr std::uint32_t segmented_format_version = 2;
    static constexpr std::size_t segmented_prefix_size = 184;
    static constexpr std::size_t segmented_file_size = 216;

    [[nodiscard]] static bool write(
        const std::string& path, const PersistenceManifest& manifest,
        std::size_t retention_count = 2,
        IPersistenceBoundaryObserver* boundary_observer = nullptr);

    [[nodiscard]] static std::optional<PersistenceManifest> restore(
        const std::string& path);
};

}  // namespace core
