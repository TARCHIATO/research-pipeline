#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unistd.h>

#include "core/SegmentedInterpretationDelivery.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

std::string base_path() {
    return (std::filesystem::temp_directory_path() /
        ("lob-segmented-delivery-" + std::to_string(::getpid()))).string();
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVSEG0001");
    assert(session);
    return {FeedId{6}, ChannelId{12}, *session, TradingDay{20261003}};
}

InterpretationDeliveryRecord snapshot_begin(
    std::uint64_t transaction, std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = transaction;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = sequence;
    record.snapshot_header.validity = StateValidity::Valid;
    return record;
}

InterpretationDeliveryRecord snapshot_commit(std::uint64_t transaction) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = transaction;
    return record;
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = sequence;
    record.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    record.event.feed_id = source().feed_id;
    record.event.channel_id = source().channel_id;
    record.event.session_id = source().session_id;
    record.event.trading_day = source().trading_day;
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return record;
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path = SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

void remove_segments(const std::string& base) {
    for (std::uint64_t index = 0; index != 3; ++index)
        std::filesystem::remove(segment_path(base, index));
}

DeliverySegmentCatalog create_catalog(const std::string& base) {
    remove_segments(base);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 0), {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
        assert(writer.append(snapshot_begin(1, 5)));
        assert(writer.append(snapshot_commit(1)));
        assert(writer.append(live(6)));
    }
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 1), {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
        assert(writer.append(live(7)));
        assert(writer.append(live(8)));
    }
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 2), {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
    }

    DeliverySegmentCatalog catalog;
    catalog.generation = 9;
    const auto first = SegmentedInterpretationDelivery::inspect(
        segment_path(base, 0), 0, DeliverySegmentState::Sealed);
    assert(first.status == SegmentedDeliveryStatus::Complete);
    assert(first.descriptor);
    assert(first.descriptor->record_count == 3);
    assert(first.descriptor->transaction_count == 1);
    assert(first.descriptor->starts_with_snapshot);
    assert(first.descriptor->first_kinetic_sequence == 5);
    assert(first.descriptor->last_kinetic_sequence == 6);
    catalog.segments.push_back(*first.descriptor);

    const auto second = SegmentedInterpretationDelivery::inspect(
        segment_path(base, 1), 1, DeliverySegmentState::Sealed,
        first.descriptor->content_digest);
    assert(second.status == SegmentedDeliveryStatus::Complete);
    assert(second.descriptor);
    assert(second.descriptor->record_count == 2);
    assert(!second.descriptor->starts_with_snapshot);
    assert(second.descriptor->first_kinetic_sequence == 7);
    assert(second.descriptor->last_kinetic_sequence == 8);
    catalog.segments.push_back(*second.descriptor);

    const auto third = SegmentedInterpretationDelivery::inspect(
        segment_path(base, 2), 2, DeliverySegmentState::Active,
        second.descriptor->content_digest);
    assert(third.status == SegmentedDeliveryStatus::Complete);
    assert(third.descriptor);
    assert(third.descriptor->record_count == 0);
    catalog.segments.push_back(*third.descriptor);
    return catalog;
}

void test_canonical_paths() {
    assert(SegmentedInterpretationDelivery::segment_path("delivery", 0) ==
           "delivery.segment.000000000000");
    assert(SegmentedInterpretationDelivery::segment_path(
               "delivery", 999999999999ULL) ==
           "delivery.segment.999999999999");
    assert(!SegmentedInterpretationDelivery::segment_path("", 0));
    assert(!SegmentedInterpretationDelivery::segment_path(
        "delivery", 1000000000000ULL));
    assert(!SegmentedInterpretationDelivery::segment_path(
        std::string("bad\0path", 8), 0));
}

void test_verification_and_aggregate_authority() {
    const auto base = base_path();
    const auto catalog = create_catalog(base);
    assert(SegmentedInterpretationDelivery::validate_catalog(catalog) ==
           DeliverySegmentCatalogError::None);
    const auto result =
        SegmentedInterpretationDelivery::verify(base, catalog);
    assert(result.status == SegmentedDeliveryStatus::Complete);
    assert(result.catalog_error == DeliverySegmentCatalogError::None);
    assert(result.segments_verified == 3);
    assert(result.total_records == 5);
    assert(result.total_transactions == 1);
    assert(result.last_source == source());
    assert(result.last_kinetic_sequence == 8);
    assert(result.total_bytes ==
           catalog.segments[0].committed_bytes +
               catalog.segments[1].committed_bytes);
    remove_segments(base);
}

void test_catalog_rejects_structural_and_continuity_faults() {
    const auto base = base_path();
    const auto catalog = create_catalog(base);

    auto fault = catalog;
    fault.segments[1].segment_index = 3;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::ContinuityViolation);

    fault = catalog;
    fault.segments[1].previous_segment_digest[0] ^= 1;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::ContinuityViolation);

    fault = catalog;
    fault.segments[0].state = DeliverySegmentState::Active;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::ContinuityViolation);

    fault = catalog;
    fault.segments[1].first_kinetic_sequence = 8;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::ContinuityViolation);

    fault = catalog;
    fault.segments[1].first_source->channel_id = ChannelId{13};
    fault.segments[1].last_source = fault.segments[1].first_source;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::ContinuityViolation);

    fault.segments[1].starts_with_snapshot = true;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::None);

    fault = catalog;
    fault.segments.erase(fault.segments.begin());
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::None);

    fault = catalog;
    fault.segments[2].state = DeliverySegmentState::Sealed;
    assert(SegmentedInterpretationDelivery::validate_catalog(fault) ==
           DeliverySegmentCatalogError::InvalidStructure);

    SegmentedDeliveryLimits limits;
    limits.maximum_segments = 2;
    assert(SegmentedInterpretationDelivery::validate_catalog(
               catalog, limits) ==
           DeliverySegmentCatalogError::LimitExceeded);
    limits = {};
    limits.maximum_total_bytes = catalog.segments[0].committed_bytes;
    assert(SegmentedInterpretationDelivery::validate_catalog(
               catalog, limits) ==
           DeliverySegmentCatalogError::LimitExceeded);
    remove_segments(base);
}

void test_filesystem_disagreement_fails_closed() {
    const auto base = base_path();
    const auto catalog = create_catalog(base);
    {
        std::ofstream output(
            segment_path(base, 1), std::ios::binary | std::ios::app);
        assert(output);
        output.put('x');
        assert(output);
    }
    const auto tampered =
        SegmentedInterpretationDelivery::verify(base, catalog);
    assert(tampered.status == SegmentedDeliveryStatus::SegmentInvalid);
    assert(tampered.segments_verified == 1);

    std::filesystem::remove(segment_path(base, 1));
    const auto missing =
        SegmentedInterpretationDelivery::verify(base, catalog);
    assert(missing.status == SegmentedDeliveryStatus::MissingSegment);
    assert(missing.segments_verified == 1);
    remove_segments(base);
}

}  // namespace

int main() {
    test_canonical_paths();
    test_verification_and_aggregate_authority();
    test_catalog_rejects_structural_and_continuity_faults();
    test_filesystem_disagreement_fails_closed();
    return 0;
}
