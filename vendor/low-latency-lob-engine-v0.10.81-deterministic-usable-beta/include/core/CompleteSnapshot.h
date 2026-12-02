#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/LobEngine.h"
#include "core/PersistenceBoundaryObserver.h"
#include "core/StateDigest.h"
#include "protocol/StockDirectory.h"

namespace core {

struct CompleteSnapshotIdentity final {
    std::uint64_t journal_sequence = 0;
    StateDigest state_digest{};
    std::optional<lob::domain::SourceIdentity> source;
    lob::utils::Sha256::Digest artifact_digest{};
};

struct CompleteSnapshotLimits final {
    std::size_t active_order_capacity = 1u << 20;
    std::size_t participant_position_capacity = 0;
    std::size_t match_capacity = 0;
    std::uint64_t maximum_file_bytes = UINT64_C(16) << 30;
};

struct RestoredCompleteSnapshot final {
    std::unique_ptr<LobEngine> engine;
    std::unique_ptr<protocol::StockDirectory> directory;
    std::uint64_t journal_sequence = 0;
    StateDigest state_digest{};
    std::optional<lob::domain::SourceIdentity> source;
    lob::utils::Sha256::Digest artifact_digest{};
};

// Complete portable snapshot format. This API accepts version 3 only; legacy
// format 2 remains isolated behind BookSnapshotFile and is never upgraded
// implicitly during restore.
class CompleteSnapshotFile final {
public:
    static constexpr std::uint32_t format_version = 3;
    static constexpr std::size_t header_prefix_size = 98;
    static constexpr std::size_t header_size = 130;

    static bool write(const std::string& path, const LobEngine& engine,
                      const protocol::StockDirectory& directory,
                      std::uint64_t journal_sequence,
                      std::size_t retention_count = 2,
                      IPersistenceBoundaryObserver* boundary_observer = nullptr,
                      CompleteSnapshotIdentity* published_identity = nullptr);

    [[nodiscard]] static std::optional<RestoredCompleteSnapshot> restore(
        const std::string& path, const CompleteSnapshotLimits& limits);

    // Validates the fixed header and complete artifact digest without decoding
    // records or allocating engine state. Full restore remains authoritative.
    [[nodiscard]] static std::optional<CompleteSnapshotIdentity>
    inspect_identity(const std::string& path,
                     const CompleteSnapshotLimits& limits);
};

}  // namespace core
