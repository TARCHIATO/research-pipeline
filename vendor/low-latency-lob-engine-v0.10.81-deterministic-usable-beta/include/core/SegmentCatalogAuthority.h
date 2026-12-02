#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>

#include "core/JournalSegmentCatalog.h"
#include "core/PersistenceManifest.h"

namespace core {

struct AuthorizedSegmentCatalog final {
    std::string path;
    journal::JournalSegmentCatalogIdentity identity;
};

[[nodiscard]] bool manifest_authorizes_segment_catalog(
    const PersistenceManifest& manifest,
    const journal::JournalSegmentCatalogIdentity& identity) noexcept;

class SegmentCatalogAuthority final {
public:
    static constexpr std::size_t maximum_candidates =
        journal::JournalSegmentCatalogFile::maximum_retention_count + 1;

    // Candidate order is authority-neutral and only chooses among exact
    // cryptographic matches. Conventionally callers pass primary first.
    [[nodiscard]] static std::optional<AuthorizedSegmentCatalog> select(
        const PersistenceManifest& manifest,
        std::span<const std::string> candidate_paths,
        const journal::JournalSegmentCatalogLimits& limits = {});
};

}  // namespace core
