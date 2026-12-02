#include "core/SegmentedReclamationPlan.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/SegmentCatalogAuthority.h"
#include "core/SegmentedEventCommitter.h"

namespace core {
namespace {

constexpr std::string_view segment_separator = ".segment.";
constexpr std::size_t segment_id_digits = 20;

std::optional<std::string> normalized_path(const std::string &path) noexcept {
  try {
    if (path.empty() || path.find('\0') != std::string::npos ||
        path.size() >= journal::JournalSegmentLayout::maximum_path_bytes)
      return std::nullopt;
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error)
      return std::nullopt;
    return absolute.lexically_normal().string();
  } catch (...) {
    return std::nullopt;
  }
}

bool same_path(const std::string &left, const std::string &right) noexcept {
  const auto normalized_left = normalized_path(left);
  const auto normalized_right = normalized_path(right);
  return normalized_left && normalized_right &&
         *normalized_left == *normalized_right;
}

std::string backup_path(const std::string &primary, std::size_t index) {
  return primary + ".bak." + std::to_string(index);
}

enum class FileObservation : std::uint8_t { Absent, Regular, Unsafe, IoError };

FileObservation observe_regular_file(const std::string &path) noexcept {
  try {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error) {
      return error == std::errc::no_such_file_or_directory
                 ? FileObservation::Absent
                 : FileObservation::IoError;
    }
    if (!std::filesystem::exists(status))
      return FileObservation::Absent;
    return std::filesystem::is_regular_file(status) ? FileObservation::Regular
                                                    : FileObservation::Unsafe;
  } catch (...) {
    return FileObservation::IoError;
  }
}

struct ManifestObservation final {
  std::string path;
  PersistenceManifest manifest;
};

struct CatalogObservation final {
  std::string path;
  journal::JournalSegmentCatalogIdentity identity;
  bool selected = false;
  bool bound = false;
};

struct SegmentObservation final {
  std::string path;
  std::uint64_t bytes = 0;
};

struct SegmentProtection final {
  std::uint64_t references = 0;
  bool selected = false;
  bool retained = false;
  bool conservative = false;
};

SegmentedReclamationPlanResult
failure(SegmentedReclamationPlanStatus status) noexcept {
  SegmentedReclamationPlanResult result;
  result.status = status;
  return result;
}

} // namespace

SegmentedReclamationPlanResult SegmentedReclamationPlanner::plan(
    SegmentedJournalEventCommitter &committer,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path,
    const journal::SegmentedJournalLimits &journal_limits) noexcept {
  try {
    auto *owner = committer.handoff_.ownership.get();
    const auto *selected =
        committer.handoff_.authority.selected_catalog_identity
            ? &*committer.handoff_.authority.selected_catalog_identity
            : nullptr;
    if (!committer.ready() || owner == nullptr || owner->guard_fd_ < 0 ||
        !owner->writer_ || !owner->writer_->is_open() || selected == nullptr ||
        selected->catalog.segments.empty()) {
      return failure(SegmentedReclamationPlanStatus::CommitterUnavailable);
    }
    if (!same_path(catalog_primary_path,
                   committer.handoff_.authority.selected_catalog_path) ||
        !same_path(manifest_primary_path,
                   committer.handoff_.authority.selected_manifest_path) ||
        same_path(catalog_primary_path, manifest_primary_path) ||
        same_path(catalog_primary_path, owner->guard_path_) ||
        same_path(manifest_primary_path, owner->guard_path_)) {
      return failure(SegmentedReclamationPlanStatus::ConfigurationInvalid);
    }
    const auto expected_active = journal::JournalSegmentLayout::path(
        journal_base_path, owner->active_segment_id_);
    if (!expected_active ||
        !same_path(*expected_active, owner->active_segment_path_) ||
        selected->catalog.segments.back().segment_id !=
            owner->active_segment_id_ ||
        selected->catalog.segments.back().state !=
            journal::JournalSegmentState::Active) {
      return failure(SegmentedReclamationPlanStatus::ConfigurationInvalid);
    }

    constexpr std::size_t maximum_backups =
        journal::JournalSegmentCatalogFile::maximum_retention_count;
    std::vector<ManifestObservation> manifests;
    std::vector<CatalogObservation> catalogs;
    manifests.reserve(maximum_backups + 1);
    catalogs.reserve(maximum_backups + 1);
    for (std::size_t index = 0; index <= maximum_backups; ++index) {
      const auto manifest_path =
          index == 0 ? manifest_primary_path
                     : backup_path(manifest_primary_path, index);
      const auto manifest_file = observe_regular_file(manifest_path);
      if (manifest_file == FileObservation::Unsafe ||
          manifest_file == FileObservation::IoError) {
        return failure(
            SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
      }
      if (manifest_file == FileObservation::Regular) {
        const auto manifest = PersistenceManifestFile::restore(manifest_path);
        if (!manifest || !manifest->segment_catalog) {
          return failure(
              SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
        }
        manifests.push_back({manifest_path, *manifest});
      }

      const auto catalog_path = index == 0
                                    ? catalog_primary_path
                                    : backup_path(catalog_primary_path, index);
      const auto catalog_file = observe_regular_file(catalog_path);
      if (catalog_file == FileObservation::Unsafe ||
          catalog_file == FileObservation::IoError) {
        return failure(
            SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
      }
      if (catalog_file == FileObservation::Regular) {
        auto identity = journal::JournalSegmentCatalogFile::restore_identity(
            catalog_path, journal_limits.catalog);
        if (!identity) {
          return failure(
              SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
        }
        catalogs.push_back({catalog_path, std::move(*identity), false, false});
      }
    }
    if (manifests.empty() || catalogs.empty()) {
      return failure(SegmentedReclamationPlanStatus::PrimaryAuthorityMismatch);
    }

    const auto primary_manifest = std::find_if(
        manifests.begin(), manifests.end(), [&](const auto &observation) {
          return same_path(observation.path, manifest_primary_path);
        });
    const auto primary_catalog = std::find_if(
        catalogs.begin(), catalogs.end(), [&](const auto &observation) {
          return same_path(observation.path, catalog_primary_path);
        });
    if (primary_manifest == manifests.end() ||
        primary_catalog == catalogs.end() ||
        primary_catalog->identity != *selected ||
        !manifest_authorizes_segment_catalog(primary_manifest->manifest,
                                             primary_catalog->identity)) {
      return failure(SegmentedReclamationPlanStatus::PrimaryAuthorityMismatch);
    }

    for (const auto &manifest : manifests) {
      bool matched = false;
      for (auto &catalog : catalogs) {
        if (manifest_authorizes_segment_catalog(manifest.manifest,
                                                catalog.identity)) {
          catalog.bound = true;
          matched = true;
        }
      }
      if (!matched) {
        return failure(
            SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
      }
    }
    for (auto &catalog : catalogs)
      catalog.selected = catalog.identity == *selected;

    const auto normalized_base = normalized_path(journal_base_path);
    if (!normalized_base)
      return failure(SegmentedReclamationPlanStatus::ConfigurationInvalid);
    const std::filesystem::path base(*normalized_base);
    const auto directory = base.parent_path();
    const auto base_name = base.filename().string();
    if (directory.empty() || base_name.empty())
      return failure(SegmentedReclamationPlanStatus::ConfigurationInvalid);
    const std::string prefix = base_name + std::string(segment_separator);

    std::map<std::uint64_t, SegmentObservation> observed_segments;
    std::error_code iteration_error;
    std::filesystem::directory_iterator iterator(directory, iteration_error);
    if (iteration_error)
      return failure(SegmentedReclamationPlanStatus::DirectoryScanFailed);
    const std::filesystem::directory_iterator end;
    for (; iterator != end; iterator.increment(iteration_error)) {
      if (iteration_error)
        return failure(SegmentedReclamationPlanStatus::DirectoryScanFailed);
      const auto name = iterator->path().filename().string();
      if (!name.starts_with(prefix))
        continue;
      const std::string_view encoded(name.data() + prefix.size(),
                                     name.size() - prefix.size());
      if (encoded.size() != segment_id_digits ||
          !std::all_of(encoded.begin(), encoded.end(),
                       [](char value) { return value >= '0' && value <= '9'; }))
        continue;
      std::uint64_t segment_id = 0;
      const auto parsed = std::from_chars(
          encoded.data(), encoded.data() + encoded.size(), segment_id);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != encoded.data() + encoded.size())
        return failure(SegmentedReclamationPlanStatus::UnsafeSegmentArtifact);
      const auto canonical =
          journal::JournalSegmentLayout::path(journal_base_path, segment_id);
      const auto normalized_entry = normalized_path(iterator->path().string());
      if (!canonical || !normalized_entry ||
          !same_path(*canonical, *normalized_entry)) {
        return failure(SegmentedReclamationPlanStatus::UnsafeSegmentArtifact);
      }
      std::error_code status_error;
      const auto status = iterator->symlink_status(status_error);
      if (status_error || !std::filesystem::is_regular_file(status))
        return failure(SegmentedReclamationPlanStatus::UnsafeSegmentArtifact);
      std::error_code size_error;
      const auto bytes = iterator->file_size(size_error);
      if (observed_segments.size() >= maximum_observed_segments)
        return failure(SegmentedReclamationPlanStatus::LimitExceeded);
      if (size_error ||
          !observed_segments
               .emplace(segment_id,
                        SegmentObservation{*normalized_entry,
                                           static_cast<std::uint64_t>(bytes)})
               .second) {
        return failure(SegmentedReclamationPlanStatus::UnsafeSegmentArtifact);
      }
    }
    if (iteration_error)
      return failure(SegmentedReclamationPlanStatus::DirectoryScanFailed);

    std::map<std::uint64_t, SegmentProtection> protections;
    for (const auto &catalog : catalogs) {
      for (const auto &descriptor : catalog.identity.catalog.segments) {
        if (!observed_segments.contains(descriptor.segment_id)) {
          return failure(
              SegmentedReclamationPlanStatus::ReferencedSegmentMissing);
        }
        auto &protection = protections[descriptor.segment_id];
        ++protection.references;
        if (catalog.selected)
          protection.selected = true;
        else if (catalog.bound)
          protection.retained = true;
        else
          protection.conservative = true;
      }
    }

    SegmentedReclamationPlanResult result;
    result.status = SegmentedReclamationPlanStatus::Planned;
    result.observed_manifest_count = manifests.size();
    result.observed_catalog_count = catalogs.size();
    result.segments.reserve(observed_segments.size());
    for (const auto &[segment_id, observation] : observed_segments) {
      const auto protection = protections.find(segment_id);
      SegmentedReclamationRecord record;
      record.segment_id = segment_id;
      record.path = observation.path;
      record.observed_bytes = observation.bytes;
      if (protection == protections.end()) {
        record.disposition = SegmentedReclamationDisposition::Reclaimable;
        ++result.reclaimable_segment_count;
      } else {
        record.catalog_reference_count = protection->second.references;
        if (protection->second.selected) {
          record.disposition =
              SegmentedReclamationDisposition::SelectedAuthority;
          ++result.selected_segment_count;
        } else if (protection->second.retained) {
          record.disposition =
              SegmentedReclamationDisposition::RetainedAuthority;
          ++result.retained_segment_count;
        } else {
          record.disposition =
              SegmentedReclamationDisposition::ConservativeCatalog;
          ++result.conservative_segment_count;
        }
      }
      result.segments.push_back(std::move(record));
    }
    return result;
  } catch (...) {
    return failure(SegmentedReclamationPlanStatus::DirectoryScanFailed);
  }
}

} // namespace core
