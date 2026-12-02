#include "core/SegmentedJournal.h"

#include <array>
#include <charconv>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "core/SegmentCatalogAuthority.h"

namespace core::journal {
namespace {

struct ObservedSegment final {
    std::uint64_t id = 0;
    std::string path;
    std::optional<std::uint64_t> requested_prefix;
    JournalScanResult scan;
};

struct LeasedSegment final {
    std::uint64_t id = 0;
    std::string path;
    JournalFileReadLease lease;
};

struct LeaseSet final {
    SegmentedJournalScanResult result;
    std::vector<LeasedSegment> segments;
};

struct Validation final {
    SegmentedJournalScanResult result;
    std::vector<ObservedSegment> observed;
};

SegmentedJournalScanResult failure(
    SegmentedJournalStatus status,
    std::optional<std::uint64_t> segment_id = std::nullopt,
    const JournalScanResult& scan = {}) {
    SegmentedJournalScanResult result;
    result.status = status;
    result.failed_segment_id = segment_id;
    result.failed_segment_scan = scan;
    return result;
}

bool add_bounded(std::uint64_t value, std::uint64_t limit,
                 std::uint64_t& total) noexcept {
    if (value > limit || total > limit - value) return false;
    total += value;
    return true;
}

bool same_scan(const JournalScanResult& left,
               const JournalScanResult& right) noexcept {
    return left.status == right.status &&
           left.decode_error == right.decode_error &&
           left.file_bytes == right.file_bytes &&
           left.committed_bytes == right.committed_bytes &&
           left.batch_count == right.batch_count &&
           left.event_count == right.event_count &&
           left.first_journal_sequence == right.first_journal_sequence &&
           left.last_journal_sequence == right.last_journal_sequence &&
           left.source == right.source &&
           left.committed_digest == right.committed_digest &&
           left.requested_prefix_digest == right.requested_prefix_digest &&
           left.requested_prefix_last_journal_sequence ==
               right.requested_prefix_last_journal_sequence;
}

bool same_observations(const std::vector<ObservedSegment>& left,
                       const std::vector<ObservedSegment>& right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].id != right[index].id ||
            left[index].path != right[index].path ||
            left[index].requested_prefix != right[index].requested_prefix ||
            !same_scan(left[index].scan, right[index].scan)) {
            return false;
        }
    }
    return true;
}

bool descriptor_matches_sealed(const JournalSegmentDescriptor& descriptor,
                               const JournalScanResult& scan) noexcept {
    return scan.committed_bytes == descriptor.committed_bytes &&
           scan.event_count == descriptor.event_count &&
           scan.first_journal_sequence == descriptor.first_journal_sequence &&
           scan.last_journal_sequence == descriptor.last_journal_sequence &&
           scan.source == descriptor.source &&
           scan.committed_digest == descriptor.content_digest;
}

bool descriptor_matches_active(const JournalSegmentDescriptor& descriptor,
                               const JournalScanResult& scan) noexcept {
    if (scan.committed_bytes < descriptor.committed_bytes ||
        scan.requested_prefix_digest != descriptor.content_digest) {
        return false;
    }
    if (descriptor.event_count == 0) {
        return !descriptor.first_journal_sequence &&
               !descriptor.last_journal_sequence && !descriptor.source &&
               !scan.requested_prefix_last_journal_sequence;
    }
    return scan.event_count >= descriptor.event_count &&
           scan.first_journal_sequence == descriptor.first_journal_sequence &&
           scan.source == descriptor.source &&
           scan.requested_prefix_last_journal_sequence ==
               descriptor.last_journal_sequence;
}

LeaseSet acquire_leases(const core::PersistenceManifest& manifest,
                        const JournalSegmentCatalogIdentity& identity,
                        const std::string& base_path,
                        const SegmentedJournalLimits& limits) {
    LeaseSet set;
    const auto canonical_digest =
        JournalSegmentCatalogCodec::artifact_digest(identity.catalog,
                                                     limits.catalog);
    if (!canonical_digest || *canonical_digest != identity.artifact_digest) {
        set.result = failure(SegmentedJournalStatus::CatalogInvalid);
        return set;
    }
    if (!core::manifest_authorizes_segment_catalog(manifest, identity)) {
        set.result = failure(SegmentedJournalStatus::ManifestMismatch);
        return set;
    }

    std::vector<std::string> paths;
    paths.reserve(identity.catalog.segments.size());
    for (const auto& descriptor : identity.catalog.segments) {
        const auto path =
            JournalSegmentLayout::path(base_path, descriptor.segment_id);
        if (!path) {
            set.result = failure(SegmentedJournalStatus::LayoutInvalid,
                                 descriptor.segment_id);
            return set;
        }
        paths.push_back(*path);
    }

    set.segments.reserve(paths.size());
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const auto id = identity.catalog.segments[index].segment_id;
        JournalFileReadLease lease(paths[index]);
        if (!lease.acquired()) {
            set.result = failure(SegmentedJournalStatus::LeaseUnavailable, id);
            return set;
        }
        for (const auto& acquired : set.segments) {
            if (lease.same_file(acquired.lease)) {
                set.result = failure(
                    SegmentedJournalStatus::DuplicateSegmentFile, id);
                return set;
            }
        }
        set.segments.push_back(
            LeasedSegment{id, std::move(paths[index]), std::move(lease)});
    }
    set.result.status = SegmentedJournalStatus::Complete;
    return set;
}

Validation validate(const JournalSegmentCatalogIdentity& identity,
                    const LeaseSet& leases,
                    const SegmentedJournalLimits& limits) {
    Validation validation;
    auto& result = validation.result;
    result.status = SegmentedJournalStatus::Complete;
    validation.observed.reserve(identity.catalog.segments.size());
    for (std::size_t index = 0;
         index < identity.catalog.segments.size(); ++index) {
        const auto& descriptor = identity.catalog.segments[index];
        const auto& leased = leases.segments[index];
        const auto requested_prefix =
            descriptor.state == JournalSegmentState::Active
                ? std::optional<std::uint64_t>{descriptor.committed_bytes}
                : std::nullopt;
        const auto segment_scan =
            leased.lease.scan(limits.file, {}, requested_prefix);
        if (segment_scan.status != JournalScanStatus::Complete) {
            const auto status =
                segment_scan.status == JournalScanStatus::LimitExceeded
                    ? SegmentedJournalStatus::LimitExceeded
                    : SegmentedJournalStatus::SegmentInvalid;
            result = failure(status, descriptor.segment_id, segment_scan);
            return validation;
        }
        const bool matches = descriptor.state == JournalSegmentState::Sealed
                                 ? descriptor_matches_sealed(descriptor,
                                                             segment_scan)
                                 : descriptor_matches_active(descriptor,
                                                             segment_scan);
        if (!matches) {
            result = failure(SegmentedJournalStatus::SegmentInvalid,
                             descriptor.segment_id, segment_scan);
            return validation;
        }
        if (!add_bounded(segment_scan.file_bytes,
                         limits.maximum_total_file_bytes,
                         result.total_file_bytes) ||
            !add_bounded(segment_scan.committed_bytes,
                         limits.maximum_total_file_bytes,
                         result.total_committed_bytes) ||
            !add_bounded(segment_scan.event_count,
                         limits.maximum_total_events, result.event_count) ||
            segment_scan.batch_count >
                std::numeric_limits<std::uint64_t>::max() -
                    result.batch_count) {
            result = failure(SegmentedJournalStatus::LimitExceeded,
                             descriptor.segment_id, segment_scan);
            return validation;
        }
        result.batch_count += segment_scan.batch_count;
        ++result.segment_count;
        validation.observed.push_back(ObservedSegment{
            descriptor.segment_id, leased.path, requested_prefix,
            segment_scan});
        if (!segment_scan.first_journal_sequence) continue;
        if (result.source && segment_scan.source != result.source) {
            result = failure(SegmentedJournalStatus::ContinuityViolation,
                             descriptor.segment_id, segment_scan);
            return validation;
        }
        if (result.last_journal_sequence &&
            (*result.last_journal_sequence ==
                 std::numeric_limits<std::uint64_t>::max() ||
             *segment_scan.first_journal_sequence !=
                 *result.last_journal_sequence + 1)) {
            result = failure(SegmentedJournalStatus::ContinuityViolation,
                             descriptor.segment_id, segment_scan);
            return validation;
        }
        if (!result.first_journal_sequence) {
            result.first_journal_sequence =
                segment_scan.first_journal_sequence;
            result.source = segment_scan.source;
        }
        result.last_journal_sequence = segment_scan.last_journal_sequence;
        if (descriptor.state == JournalSegmentState::Active &&
            segment_scan.committed_bytes > descriptor.committed_bytes) {
            result.active_segment_extended = true;
        }
    }
    return validation;
}

}  // namespace

std::optional<std::string> JournalSegmentLayout::path(
    const std::string& base_path, std::uint64_t segment_id) {
    constexpr std::string_view separator = ".segment.";
    constexpr std::size_t digits = 20;
    if (base_path.empty() || base_path.find('\0') != std::string::npos ||
        base_path.size() > maximum_path_bytes - separator.size() - digits) {
        return std::nullopt;
    }
    std::array<char, digits> encoded{};
    const auto converted = std::to_chars(
        encoded.data(), encoded.data() + encoded.size(), segment_id);
    if (converted.ec != std::errc{}) return std::nullopt;
    const auto used = static_cast<std::size_t>(converted.ptr - encoded.data());
    std::string result;
    result.reserve(base_path.size() + separator.size() + digits);
    result.append(base_path);
    result.append(separator);
    result.append(digits - used, '0');
    result.append(encoded.data(), used);
    return result;
}

SegmentedJournalScanResult SegmentedJournalScanner::scan(
    const core::PersistenceManifest& manifest,
    const JournalSegmentCatalogIdentity& identity,
    const std::string& base_path, const SegmentedJournalLimits& limits) {
    const auto leases = acquire_leases(manifest, identity, base_path, limits);
    if (!leases.result) return leases.result;
    return validate(identity, leases, limits).result;
}

SegmentedJournalScanResult SegmentedJournalScanner::replay(
    const core::PersistenceManifest& manifest,
    const JournalSegmentCatalogIdentity& identity,
    const std::string& base_path, const BatchVisitor& visitor,
    const SegmentedJournalLimits& limits) {
    const auto leases = acquire_leases(manifest, identity, base_path, limits);
    if (!leases.result) return leases.result;
    auto baseline = validate(identity, leases, limits);
    if (!baseline.result || !visitor) {
        if (baseline.result && !visitor) {
            baseline.result.status = SegmentedJournalStatus::VisitorRejected;
        }
        return baseline.result;
    }
    for (std::size_t index = 0; index < baseline.observed.size(); ++index) {
        const auto& expected = baseline.observed[index];
        const auto replayed = leases.segments[index].lease.scan(
            limits.file, visitor, expected.requested_prefix);
        if (replayed.status == JournalScanStatus::VisitorRejected) {
            return failure(SegmentedJournalStatus::VisitorRejected,
                           expected.id, replayed);
        }
        if (!same_scan(expected.scan, replayed)) {
            return failure(SegmentedJournalStatus::ChangedDuringReplay,
                           expected.id, replayed);
        }
    }
    const auto final = validate(identity, leases, limits);
    if (!final.result ||
        !same_observations(baseline.observed, final.observed)) {
        return failure(SegmentedJournalStatus::ChangedDuringReplay,
                       final.result.failed_segment_id,
                       final.result.failed_segment_scan);
    }
    baseline.result.replay_completed = true;
    return baseline.result;
}

}  // namespace core::journal
