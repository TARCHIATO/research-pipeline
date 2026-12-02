#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/JournalFile.h"
#include "core/JournalSegmentCatalog.h"
#include "core/PersistenceManifest.h"

namespace core::journal {

class JournalSegmentLayout final {
public:
    static constexpr std::size_t maximum_path_bytes = 4096;

    [[nodiscard]] static std::optional<std::string> path(
        const std::string& base_path, std::uint64_t segment_id);
};

struct SegmentedJournalLimits final {
    JournalSegmentCatalogLimits catalog{};
    JournalFileLimits file{};
    std::uint64_t maximum_total_file_bytes = UINT64_C(1) << 40;
    std::uint64_t maximum_total_events = UINT64_C(1) << 40;
};

enum class SegmentedJournalStatus : std::uint8_t {
    Complete,
    CatalogInvalid,
    ManifestMismatch,
    LayoutInvalid,
    LeaseUnavailable,
    DuplicateSegmentFile,
    SegmentInvalid,
    ContinuityViolation,
    LimitExceeded,
    VisitorRejected,
    ChangedDuringReplay,
};

struct SegmentedJournalScanResult final {
    SegmentedJournalStatus status = SegmentedJournalStatus::CatalogInvalid;
    std::optional<std::uint64_t> failed_segment_id;
    JournalScanResult failed_segment_scan{};
    std::uint64_t segment_count = 0;
    std::uint64_t total_file_bytes = 0;
    std::uint64_t total_committed_bytes = 0;
    std::uint64_t batch_count = 0;
    std::uint64_t event_count = 0;
    std::optional<std::uint64_t> first_journal_sequence;
    std::optional<std::uint64_t> last_journal_sequence;
    std::optional<lob::domain::SourceIdentity> source;
    bool active_segment_extended = false;
    bool replay_completed = false;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == SegmentedJournalStatus::Complete;
    }
};

class SegmentedJournalScanner final {
public:
    using BatchVisitor = JournalFileScanner::BatchVisitor;

    [[nodiscard]] static SegmentedJournalScanResult scan(
        const core::PersistenceManifest& manifest,
        const JournalSegmentCatalogIdentity& identity,
        const std::string& base_path,
        const SegmentedJournalLimits& limits = {});

    [[nodiscard]] static SegmentedJournalScanResult replay(
        const core::PersistenceManifest& manifest,
        const JournalSegmentCatalogIdentity& identity,
        const std::string& base_path, const BatchVisitor& visitor,
        const SegmentedJournalLimits& limits = {});
};

}  // namespace core::journal
