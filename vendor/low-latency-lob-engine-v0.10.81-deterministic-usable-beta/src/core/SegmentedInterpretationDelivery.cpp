#include "core/SegmentedInterpretationDelivery.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace core::interpretation {
namespace {

using Digest = lob::utils::Sha256::Digest;
using SourceIdentity = lob::domain::SourceIdentity;

bool all_zero(const Digest& value) noexcept {
    return std::all_of(value.begin(), value.end(),
                       [](std::uint8_t byte) { return byte == 0; });
}

std::optional<SourceIdentity> source_of(
    const InterpretationDeliveryRecord& record) noexcept {
    if (record.type == DeliveryRecordType::SnapshotBegin)
        return record.snapshot_header.source;
    if (record.type == DeliveryRecordType::ReplayEvent ||
        record.type == DeliveryRecordType::LiveEvent) {
        return SourceIdentity{
            record.event.feed_id, record.event.channel_id,
            record.event.session_id, record.event.trading_day};
    }
    return std::nullopt;
}

std::optional<std::uint64_t> sequence_of(
    const InterpretationDeliveryRecord& record) noexcept {
    if (record.type == DeliveryRecordType::SnapshotBegin)
        return record.snapshot_header.last_kinetic_sequence;
    if (record.type == DeliveryRecordType::ReplayEvent ||
        record.type == DeliveryRecordType::LiveEvent)
        return record.event.kinetic_sequence;
    return std::nullopt;
}

struct FileDigest final {
    Digest value{};
    std::uint64_t bytes = 0;
};

std::optional<FileDigest> digest_file(
    const std::string& path, std::uint64_t expected_bytes) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;

    lob::utils::Sha256 hash;
    std::array<char, 64 * 1024> buffer{};
    std::uint64_t total = 0;
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count < 0) return std::nullopt;
        if (count == 0) break;
        const auto amount = static_cast<std::uint64_t>(count);
        if (total > expected_bytes || amount > expected_bytes - total)
            return std::nullopt;
        hash.update(buffer.data(), static_cast<std::size_t>(count));
        total += amount;
    }
    if (input.bad() || total != expected_bytes) return std::nullopt;
    return FileDigest{hash.finish(), total};
}

bool valid_state(DeliverySegmentState state) noexcept {
    return state == DeliverySegmentState::Sealed ||
           state == DeliverySegmentState::Active;
}

SegmentedDeliveryStatus scan_failure(DeliveryFileScanStatus status) noexcept {
    if (status == DeliveryFileScanStatus::LimitExceeded)
        return SegmentedDeliveryStatus::LimitExceeded;
    if (status == DeliveryFileScanStatus::IoError)
        return SegmentedDeliveryStatus::IoError;
    return SegmentedDeliveryStatus::SegmentInvalid;
}

}  // namespace

std::optional<std::string> SegmentedInterpretationDelivery::segment_path(
    const std::string& base_path, std::uint64_t segment_index) {
    if (base_path.empty() || base_path.find('\0') != std::string::npos ||
        segment_index > maximum_segment_index)
        return std::nullopt;
    std::ostringstream path;
    path << base_path << ".segment." << std::setfill('0') << std::setw(12)
         << segment_index;
    return path.str();
}

DeliverySegmentInspection SegmentedInterpretationDelivery::inspect(
    const std::string& path, std::uint64_t segment_index,
    DeliverySegmentState state, const Digest& previous_segment_digest,
    const SegmentedDeliveryLimits& limits) {
    DeliverySegmentInspection result;
    if (path.empty() || path.find('\0') != std::string::npos ||
        segment_index > maximum_segment_index || !valid_state(state)) {
        result.status = SegmentedDeliveryStatus::InvalidPath;
        return result;
    }

    std::error_code error;
    const auto filesystem_path = std::filesystem::path(path);
    const bool exists = std::filesystem::exists(filesystem_path, error);
    if (error) return result;
    if (!exists) {
        result.status = SegmentedDeliveryStatus::MissingSegment;
        return result;
    }
    if (!std::filesystem::is_regular_file(filesystem_path, error) || error)
        return result;
    const auto size = std::filesystem::file_size(filesystem_path, error);
    if (error) return result;
    if (size > limits.maximum_segment_bytes ||
        size > limits.file.maximum_file_bytes) {
        result.status = SegmentedDeliveryStatus::LimitExceeded;
        result.scan_status = DeliveryFileScanStatus::LimitExceeded;
        return result;
    }

    const auto before = digest_file(path, size);
    if (!before) return result;

    std::optional<SourceIdentity> first_source;
    std::optional<std::uint64_t> first_sequence;
    bool first_record = true;
    bool starts_with_snapshot = false;
    const auto scan = InterpretationDeliveryFileScanner::scan(
        path, limits.file, [&](const InterpretationDeliveryRecord& record) {
            if (first_record) {
                starts_with_snapshot =
                    record.type == DeliveryRecordType::SnapshotBegin;
                first_record = false;
            }
            if (!first_source) first_source = source_of(record);
            if (!first_sequence) first_sequence = sequence_of(record);
            return true;
        });
    result.scan_status = scan.status;
    if (scan.status != DeliveryFileScanStatus::Complete ||
        scan.committed_bytes != size) {
        result.status = scan_failure(scan.status);
        return result;
    }

    const auto after = digest_file(path, size);
    if (!after || before->bytes != after->bytes ||
        before->value != after->value) {
        result.status = SegmentedDeliveryStatus::IoError;
        return result;
    }
    if (scan.record_count != 0 &&
        (!first_source || !first_sequence || !scan.source ||
         !scan.last_kinetic_sequence)) {
        result.status = SegmentedDeliveryStatus::SegmentInvalid;
        return result;
    }

    DeliverySegmentDescriptor descriptor;
    descriptor.segment_index = segment_index;
    descriptor.state = state;
    descriptor.committed_bytes = scan.committed_bytes;
    descriptor.record_count = scan.record_count;
    descriptor.transaction_count = scan.transaction_count;
    descriptor.first_source = first_source;
    descriptor.last_source = scan.source;
    descriptor.first_kinetic_sequence = first_sequence;
    descriptor.last_kinetic_sequence = scan.last_kinetic_sequence;
    descriptor.starts_with_snapshot = starts_with_snapshot;
    descriptor.content_digest = after->value;
    descriptor.previous_segment_digest = previous_segment_digest;
    result.status = SegmentedDeliveryStatus::Complete;
    result.descriptor = std::move(descriptor);
    return result;
}

DeliverySegmentCatalogError SegmentedInterpretationDelivery::validate_catalog(
    const DeliverySegmentCatalog& catalog,
    const SegmentedDeliveryLimits& limits) noexcept {
    using Error = DeliverySegmentCatalogError;
    if (catalog.segments.empty()) return Error::InvalidStructure;
    if (catalog.segments.size() > limits.maximum_segments)
        return Error::LimitExceeded;

    lob::utils::Sha256 empty_hash;
    const auto empty_digest = empty_hash.finish();
    std::uint64_t total_bytes = 0;
    for (std::size_t index = 0; index < catalog.segments.size(); ++index) {
        const auto& segment = catalog.segments[index];
        const bool final = index + 1 == catalog.segments.size();
        if (!valid_state(segment.state) ||
            segment.segment_index > maximum_segment_index)
            return Error::InvalidStructure;
        if (segment.state == DeliverySegmentState::Active && !final)
            return Error::ContinuityViolation;
        if (index == 0) {
            if ((segment.segment_index == 0 &&
                 !all_zero(segment.previous_segment_digest)) ||
                (segment.segment_index != 0 &&
                 all_zero(segment.previous_segment_digest)))
                return Error::ContinuityViolation;
        } else {
            const auto& previous = catalog.segments[index - 1];
            if (previous.segment_index == maximum_segment_index ||
                segment.segment_index != previous.segment_index + 1 ||
                segment.previous_segment_digest != previous.content_digest)
                return Error::ContinuityViolation;
        }

        if (segment.committed_bytes > limits.maximum_segment_bytes ||
            segment.committed_bytes > limits.file.maximum_file_bytes)
            return Error::LimitExceeded;
        if (segment.committed_bytes > limits.maximum_total_bytes ||
            total_bytes > limits.maximum_total_bytes -
                              segment.committed_bytes)
            return Error::LimitExceeded;
        total_bytes += segment.committed_bytes;

        if (segment.record_count == 0) {
            if (!final || segment.state != DeliverySegmentState::Active ||
                segment.committed_bytes != 0 ||
                segment.transaction_count != 0 || segment.first_source ||
                segment.last_source || segment.first_kinetic_sequence ||
                segment.last_kinetic_sequence ||
                segment.starts_with_snapshot ||
                segment.content_digest != empty_digest)
                return Error::InvalidStructure;
            continue;
        }
        if (segment.committed_bytes == 0 || !segment.first_source ||
            !segment.last_source || !segment.first_kinetic_sequence ||
            !segment.last_kinetic_sequence ||
            *segment.first_source != *segment.last_source ||
            *segment.first_kinetic_sequence >
                *segment.last_kinetic_sequence ||
            segment.record_count >
                segment.committed_bytes /
                    InterpretationDeliveryRecordCodec::minimum_record_size ||
            segment.transaction_count > segment.record_count / 2 ||
            all_zero(segment.content_digest))
            return Error::InvalidStructure;

        if (index != 0 && !segment.starts_with_snapshot) {
            const auto& previous = catalog.segments[index - 1];
            if (!previous.last_source || !previous.last_kinetic_sequence ||
                *segment.first_source != *previous.last_source ||
                *previous.last_kinetic_sequence ==
                    std::numeric_limits<std::uint64_t>::max() ||
                *segment.first_kinetic_sequence !=
                    *previous.last_kinetic_sequence + 1)
                return Error::ContinuityViolation;
        }
    }
    return Error::None;
}

SegmentedDeliveryVerification SegmentedInterpretationDelivery::verify(
    const std::string& base_path, const DeliverySegmentCatalog& catalog,
    const SegmentedDeliveryLimits& limits) {
    SegmentedDeliveryVerification result;
    if (base_path.empty() || base_path.find('\0') != std::string::npos) {
        result.status = SegmentedDeliveryStatus::InvalidPath;
        return result;
    }
    result.catalog_error = validate_catalog(catalog, limits);
    if (result.catalog_error != DeliverySegmentCatalogError::None) {
        result.status = result.catalog_error ==
                                DeliverySegmentCatalogError::LimitExceeded
            ? SegmentedDeliveryStatus::LimitExceeded
            : SegmentedDeliveryStatus::CatalogInvalid;
        return result;
    }

    for (const auto& expected : catalog.segments) {
        const auto path = segment_path(base_path, expected.segment_index);
        if (!path) {
            result.status = SegmentedDeliveryStatus::InvalidPath;
            return result;
        }
        const auto inspected = inspect(
            *path, expected.segment_index, expected.state,
            expected.previous_segment_digest, limits);
        if (inspected.status != SegmentedDeliveryStatus::Complete ||
            !inspected.descriptor) {
            result.status = inspected.status;
            return result;
        }
        if (*inspected.descriptor != expected) {
            result.status = SegmentedDeliveryStatus::DescriptorMismatch;
            return result;
        }
        ++result.segments_verified;
        result.total_bytes += expected.committed_bytes;
        result.total_records += expected.record_count;
        result.total_transactions += expected.transaction_count;
        if (expected.last_source) result.last_source = expected.last_source;
        if (expected.last_kinetic_sequence)
            result.last_kinetic_sequence = expected.last_kinetic_sequence;
    }
    result.status = SegmentedDeliveryStatus::Complete;
    return result;
}

}  // namespace core::interpretation
