#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentCatalog.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

std::string path(const char* suffix) {
    return (std::filesystem::temp_directory_path() /
        ("lob-async-delivery-" + std::to_string(::getpid()) + suffix)).string();
}

SourceIdentity source() {
    const auto session = SessionId::from_text("ASYNCOUT01");
    assert(session);
    return {FeedId{2}, ChannelId{4}, *session, TradingDay{20260911}};
}

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.kinetic_sequence = sequence;
    value.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.feed_id = source().feed_id;
    value.channel_id = source().channel_id;
    value.session_id = source().session_id;
    value.trading_day = source().trading_day;
    value.validity = value.validity_before = value.validity_after =
        static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

InterpretationSnapshotHeader header(std::uint64_t sequence,
                                    std::uint32_t instruments) {
    InterpretationSnapshotHeader value{};
    value.source = source();
    value.last_kinetic_sequence = sequence;
    value.validity = StateValidity::Valid;
    value.instrument_count = instruments;
    return value;
}

bool wait_for(const auto& predicate) {
    for (std::size_t attempt = 0; attempt < 500; ++attempt) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

AsyncInterpretationDeliveryFileSink::Config config(const std::string& file) {
    AsyncInterpretationDeliveryFileSink::Config value;
    value.path = file;
    value.queue = {8, 8};
    value.file.maximum_transaction_records = 8;
    value.sync_mode = DeliveryFileSyncMode::None;
    return value;
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto value =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(value);
    return *value;
}

void remove_segmented_artifacts(
    const std::string& base, const std::string& catalog) {
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(base, index));
    std::filesystem::remove(
        base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(catalog);
    std::filesystem::remove(catalog + ".tmp");
    std::filesystem::remove(catalog + ".bak.1");
    std::filesystem::remove(catalog + ".bak.2");
}

void seed_segmented_authority(
    const std::string& base, const std::string& catalog) {
    remove_segmented_artifacts(base, catalog);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        InterpretationDeliveryRecord begin{};
        begin.type = DeliveryRecordType::SnapshotBegin;
        begin.transaction_id = 17;
        begin.snapshot_header = header(5, 0);
        InterpretationDeliveryRecord commit{};
        commit.type = DeliveryRecordType::SnapshotCommit;
        commit.transaction_id = 17;
        InterpretationDeliveryRecord live_record{};
        live_record.type = DeliveryRecordType::LiveEvent;
        live_record.event = event(6);
        assert(writer.append(begin));
        assert(writer.append(commit));
        assert(writer.append(live_record));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(base, 0), 0, DeliverySegmentState::Active);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        catalog, DeliverySegmentCatalog{1, {*inspected.descriptor}}, 2));
}

void test_async_commit_drain_and_restart_continuity() {
    const auto file = path("-complete.bin");
    std::filesystem::remove(file);
    {
        AsyncInterpretationDeliveryFileSink sink(config(file));
        assert(sink.ready());
        assert(sink.begin_snapshot(header(5, 1)));
        InterpretationInstrument instrument{};
        instrument.instrument_id = 7;
        instrument.price_scale = 4;
        assert(sink.snapshot_instrument(instrument));
        assert(sink.commit_snapshot());
        assert(sink.live_event(event(6)));
        assert(wait_for([&] { return sink.persisted_records() == 4; }));
        assert(!sink.failed() && sink.failure_count() == 0);
        sink.close();
        assert(sink.status().closed && !sink.status().running);
    }
    auto scan = InterpretationDeliveryFileScanner::scan(file);
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == 4 && scan.last_kinetic_sequence == 6);

    {
        AsyncInterpretationDeliveryFileSink sink(config(file));
        assert(sink.persisted_records() == 4);
        assert(sink.begin_snapshot(header(6, 0)));
        assert(sink.commit_snapshot());
        assert(sink.live_event(event(7)));
        assert(wait_for([&] { return sink.persisted_records() == 7; }));
    }
    scan = InterpretationDeliveryFileScanner::scan(file);
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == 7 && scan.transaction_count == 2);
    assert(scan.last_kinetic_sequence == 7);
    std::filesystem::remove(file);
}

void test_open_and_worker_failures_are_sticky() {
    auto invalid = config(path("-missing/invalid.bin"));
    AsyncInterpretationDeliveryFileSink open_failure(invalid);
    assert(open_failure.failed() && !open_failure.ready());
    assert(open_failure.failure_count() == 1);

    const auto file = path("-limit.bin");
    std::filesystem::remove(file);
    auto limited = config(file);
    limited.file.maximum_file_bytes = 100;
    AsyncInterpretationDeliveryFileSink sink(limited);
    assert(sink.ready());
    assert(sink.begin_snapshot(header(1, 0)));
    assert(sink.commit_snapshot());
    assert(wait_for([&] { return sink.failed(); }));
    assert(!sink.ready() && sink.failure_count() == 1);
    assert(!sink.live_event(event(2)));
    sink.close();
    std::filesystem::remove(file);
}

void test_snapshot_larger_than_queue_streams_to_file() {
    const auto file = path("-streaming.bin");
    std::filesystem::remove(file);
    auto value = config(file);
    value.queue = {2, 202, 1000};
    value.file.maximum_transaction_records = 202;
    AsyncInterpretationDeliveryFileSink sink(value);
    assert(sink.ready());
    auto snapshot = header(10, 0);
    snapshot.active_order_count = 200;
    assert(sink.begin_snapshot(snapshot));
    for (std::uint64_t id = 1; id <= 200; ++id) {
        InterpretationOrder order{};
        order.instrument_id = 7;
        order.order_id = id;
        order.price_ticks = 100;
        order.quantity = 1;
        order.side = 1;
        if (!sink.snapshot_order(order)) {
            const auto status = sink.status();
            std::cerr << "streaming order rejected at " << id
                      << " failed=" << status.failed
                      << " queued=" << status.queue.queued_commands
                      << " waits=" << status.queue.producer_waits
                      << " timeouts=" << status.queue.producer_timeouts
                      << " rejections=" << status.queue.rejections << '\n';
            assert(false);
        }
    }
    assert(sink.commit_snapshot());
    assert(wait_for([&] { return sink.persisted_records() == 202; }));
    assert(!sink.failed());
    assert(sink.status().queue.high_watermark <= 3);
    sink.close();
    const auto scan = InterpretationDeliveryFileScanner::scan(file);
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == 202 && scan.transaction_count == 1);
    std::filesystem::remove(file);
}

void test_segment_rotation_drains_reopens_and_resumes() {
    const auto base = path("-rotation");
    const auto catalog = base + ".catalog";
    seed_segmented_authority(base, catalog);
    {
        auto value = config(segment_path(base, 0));
        value.sync_mode = DeliveryFileSyncMode::Full;
        AsyncInterpretationDeliveryFileSink sink(value);
        assert(sink.ready());
        assert(sink.persisted_records() == 3);
        assert(sink.current_segment_records() == 3);
        assert(sink.current_segment_committed_bytes() > 0);
        assert(sink.live_event(event(7)));
        assert(wait_for([&] { return sink.persisted_records() == 4; }));
        assert(sink.current_segment_records() == 4);

        const auto rotation = sink.rotate_segment(base, catalog);
        assert(rotation);
        assert(rotation.status == AsyncDeliveryRotationStatus::Rotated);
        assert(rotation.storage.published_catalog->catalog.generation == 2);
        assert(sink.ready());
        assert(sink.status().admission_open);
        assert(sink.status().rotation_failures == 0);
        assert(sink.rotation_failure_count() == 0);
        assert(sink.status().rotation_successes == 1);
        assert(sink.rotation_success_count() == 1);
        assert(sink.persisted_records() == 4);
        assert(sink.current_segment_records() == 0);
        assert(sink.current_segment_committed_bytes() == 0);

        assert(sink.live_event(event(8)));
        assert(wait_for([&] { return sink.persisted_records() == 5; }));
        assert(sink.current_segment_records() == 1);
        assert(sink.current_segment_committed_bytes() > 0);
        sink.close();
        assert(!sink.status().admission_open);
    }

    const auto second = InterpretationDeliverySegmentRotation::rotate(
        base, catalog);
    assert(second);
    assert(second.published_catalog->catalog.generation == 3);
    assert(second.published_catalog->catalog.segments.size() == 3);
    assert(second.published_catalog->catalog.segments[1]
               .last_kinetic_sequence == 8);
    assert(SegmentedInterpretationDelivery::verify(
               base, second.published_catalog->catalog).status ==
           SegmentedDeliveryStatus::Complete);
    remove_segmented_artifacts(base, catalog);
}

void test_rotation_refuses_active_transaction_without_stopping_sink() {
    const auto base = path("-rotation-transaction");
    const auto catalog = base + ".catalog";
    seed_segmented_authority(base, catalog);
    {
        AsyncInterpretationDeliveryFileSink sink(
            config(segment_path(base, 0)));
        assert(sink.ready());
        assert(sink.begin_snapshot(header(6, 0)));
        const auto blocked = sink.rotate_segment(base, catalog);
        assert(!blocked);
        assert(blocked.status ==
               AsyncDeliveryRotationStatus::TransactionActive);
        assert(sink.ready());
        assert(sink.status().rotation_failures == 1);
        sink.abort_snapshot();
        assert(wait_for([&] { return sink.queued_records() == 0; }));
        assert(sink.live_event(event(7)));
        assert(wait_for([&] { return sink.persisted_records() == 4; }));
        assert(sink.rotate_segment(base, catalog));
    }
    remove_segmented_artifacts(base, catalog);
}

void test_rotation_of_empty_active_segment_resumes_same_writer() {
    const auto base = path("-rotation-empty");
    const auto catalog = base + ".catalog";
    seed_segmented_authority(base, catalog);
    {
        AsyncInterpretationDeliveryFileSink sink(
            config(segment_path(base, 0)));
        assert(sink.rotate_segment(base, catalog));
        const auto empty = sink.rotate_segment(base, catalog);
        assert(!empty);
        assert(empty.status ==
               AsyncDeliveryRotationStatus::ActiveSegmentEmpty);
        assert(sink.ready());
        assert(sink.live_event(event(7)));
        assert(wait_for([&] { return sink.persisted_records() == 4; }));
    }
    remove_segmented_artifacts(base, catalog);
}

void test_rotation_refuses_exhausted_catalog_before_handoff() {
    const auto base = path("-rotation-capacity");
    const auto catalog = base + ".catalog";
    seed_segmented_authority(base, catalog);
    {
        AsyncInterpretationDeliveryFileSink sink(
            config(segment_path(base, 0)));
        DeliverySegmentCatalogCodecLimits limits;
        limits.delivery.maximum_segments = 1;
        const auto blocked = sink.rotate_segment(
            base, catalog, 2, limits);
        assert(!blocked);
        assert(blocked.status ==
               AsyncDeliveryRotationStatus::CatalogCapacityExhausted);
        assert(sink.ready());
        assert(!sink.failed());
        assert(sink.rotation_failure_count() == 1);
        assert(sink.segment_catalog_segments() == 1);
        assert(sink.segment_catalog_capacity_remaining() == 0);
        assert(sink.live_event(event(7)));
        assert(wait_for([&] { return sink.persisted_records() == 4; }));
    }
    const auto selected = InterpretationDeliverySegmentAuthority::select_primary(
        base, catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation == 1);
    assert(selected.observed_active->record_count == 4);
    remove_segmented_artifacts(base, catalog);
}

}  // namespace

int main() {
    test_async_commit_drain_and_restart_continuity();
    test_open_and_worker_failures_are_sticky();
    test_snapshot_larger_than_queue_streams_to_file();
    test_segment_rotation_drains_reopens_and_resumes();
    test_rotation_refuses_active_transaction_without_stopping_sink();
    test_rotation_of_empty_active_segment_resumes_same_writer();
    test_rotation_refuses_exhausted_catalog_before_handoff();
    std::cout << "async interpretation delivery file sink tests passed\n";
    return 0;
}
