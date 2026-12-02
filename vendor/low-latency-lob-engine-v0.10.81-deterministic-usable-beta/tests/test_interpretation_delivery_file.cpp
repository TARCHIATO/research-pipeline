#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

#include "core/InterpretationDeliveryFile.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

std::string path(const char* suffix) {
    return (std::filesystem::temp_directory_path() /
        ("lob-delivery-file-" + std::to_string(::getpid()) + suffix)).string();
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DELIVERY01");
    assert(session);
    return {FeedId{3}, ChannelId{8}, *session, TradingDay{20260911}};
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

InterpretationDeliveryRecord snapshot_begin(std::uint64_t id,
                                             std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = id;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = sequence;
    record.snapshot_header.validity = StateValidity::Valid;
    record.snapshot_header.instrument_count = 1;
    record.snapshot_header.active_order_count = 1;
    return record;
}

InterpretationDeliveryRecord snapshot_instrument(std::uint64_t id) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotInstrument;
    record.transaction_id = id;
    record.instrument.instrument_id = 7;
    record.instrument.price_scale = 4;
    return record;
}

InterpretationDeliveryRecord snapshot_order(std::uint64_t id) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotOrder;
    record.transaction_id = id;
    record.order.instrument_id = 7;
    record.order.order_id = 99;
    record.order.price_ticks = 1234;
    record.order.quantity = 10;
    record.order.side = 1;
    return record;
}

InterpretationDeliveryRecord commit(std::uint64_t id) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = id;
    return record;
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event = event(sequence);
    return record;
}

InterpretationDeliveryRecord replay_begin(
    std::uint64_t id, std::uint64_t first, std::uint64_t last) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::ReplayBegin;
    record.transaction_id = id;
    record.replay_header.request_id = id;
    record.replay_header.status = ControlResponseStatus::ReplayAvailable;
    record.replay_header.server_kinetic_sequence = last;
    record.replay_header.replay_first_sequence = first;
    record.replay_header.replay_last_sequence = last;
    record.replay_header.replay_frame_count = last - first + 1;
    return record;
}

InterpretationDeliveryRecord replay_event(
    std::uint64_t id, std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::ReplayEvent;
    record.transaction_id = id;
    record.event = event(sequence);
    return record;
}

InterpretationDeliveryRecord replay_commit(std::uint64_t id) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::ReplayCommit;
    record.transaction_id = id;
    return record;
}

void append_raw(const std::string& file,
                const std::vector<std::uint8_t>& bytes) {
    std::ofstream output(file, std::ios::binary | std::ios::app);
    assert(output);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(output);
}

void test_transaction_visibility_and_live_continuity() {
    const auto file = path("-complete.bin");
    std::filesystem::remove(file);
    {
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::None);
        assert(writer.is_open());
        InterpretationDeliveryFileWriter competing(
            file, {}, DeliveryFileSyncMode::None);
        assert(!competing.is_open());

        assert(writer.append(snapshot_begin(1, 5)));
        assert(writer.append(snapshot_instrument(1)));
        assert(writer.append(snapshot_order(1)));
        const auto before_commit =
            InterpretationDeliveryFileScanner::scan(file);
        assert(before_commit.status ==
               DeliveryFileScanStatus::IncompleteTransaction);
        assert(before_commit.record_count == 0);
        assert(writer.append(commit(1)));
        assert(writer.append(live(6)));
        assert(!writer.append(live(8)));
    }

    std::vector<DeliveryRecordType> visited;
    const auto scan = InterpretationDeliveryFileScanner::scan(
        file, {}, [&](const InterpretationDeliveryRecord& record) {
            visited.push_back(record.type);
            return true;
        });
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == 5 && scan.transaction_count == 1);
    assert(scan.last_kinetic_sequence == 6);
    assert(scan.source == source());
    assert((visited == std::vector<DeliveryRecordType>{
        DeliveryRecordType::SnapshotBegin,
        DeliveryRecordType::SnapshotInstrument,
        DeliveryRecordType::SnapshotOrder,
        DeliveryRecordType::SnapshotCommit,
        DeliveryRecordType::LiveEvent}));
    std::filesystem::remove(file);
}

void test_streamed_transaction_abort_restores_visible_boundary() {
    const auto file = path("-abort.bin");
    std::filesystem::remove(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None);
    assert(writer.is_open());
    assert(writer.append(snapshot_begin(12, 20)));
    assert(writer.append(snapshot_instrument(12)));
    assert(writer.transaction_active());
    assert(std::filesystem::file_size(file) > 0);
    assert(InterpretationDeliveryFileScanner::scan(file).status ==
           DeliveryFileScanStatus::IncompleteTransaction);
    assert(!writer.abort_transaction(99));
    assert(writer.abort_transaction(12));
    assert(!writer.transaction_active());
    assert(std::filesystem::file_size(file) == writer.committed_bytes());
    const auto scan = InterpretationDeliveryFileScanner::scan(file);
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == 0);
    assert(writer.append(snapshot_begin(13, 20)));
    assert(writer.append(snapshot_instrument(13)));
    assert(writer.append(snapshot_order(13)));
    assert(writer.append(commit(13)));
    std::filesystem::remove(file);
}

void test_incremental_scan_replay_and_large_snapshot() {
    const auto file = path("-large-scan.bin");
    std::filesystem::remove(file);
    constexpr std::uint64_t order_count = 5000;
    {
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::None);
        auto begin = snapshot_begin(20, 5);
        begin.snapshot_header.instrument_count = 0;
        begin.snapshot_header.active_order_count = order_count;
        assert(writer.append(begin));
        for (std::uint64_t id = 1; id <= order_count; ++id) {
            auto order = snapshot_order(20);
            order.order.order_id = id;
            assert(writer.append(order));
        }
        assert(writer.append(commit(20)));
        assert(writer.append(replay_begin(21, 6, 7)));
        assert(writer.append(replay_event(21, 6)));
        assert(writer.append(replay_event(21, 7)));
        assert(writer.append(replay_commit(21)));
    }
    std::uint64_t visited = 0;
    const auto scan = InterpretationDeliveryFileScanner::scan(
        file, {}, [&](const InterpretationDeliveryRecord&) {
            ++visited;
            return true;
        });
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.transaction_count == 2);
    assert(scan.record_count == order_count + 6);
    assert(visited == scan.record_count);
    assert(scan.last_kinetic_sequence == 7);
    std::filesystem::remove(file);
}

void test_visitor_scan_refuses_concurrent_writer() {
    const auto file = path("-visitor-lock.bin");
    std::filesystem::remove(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None);
    assert(writer.is_open());
    assert(writer.append(live(1)));
    bool visited = false;
    const auto scan = InterpretationDeliveryFileScanner::scan(
        file, {}, [&](const InterpretationDeliveryRecord&) {
            visited = true;
            return true;
        });
    assert(scan.status == DeliveryFileScanStatus::IoError);
    assert(!visited);
    std::filesystem::remove(file);
}

void test_complete_uncommitted_transaction_is_repaired() {
    const auto file = path("-transaction-tail.bin");
    std::filesystem::remove(file);
    const auto begin = InterpretationDeliveryRecordCodec::encode(
        snapshot_begin(4, 10));
    const auto instrument = InterpretationDeliveryRecordCodec::encode(
        snapshot_instrument(4));
    assert(begin && instrument);
    append_raw(file, *begin);
    append_raw(file, *instrument);
    const auto incomplete = InterpretationDeliveryFileScanner::scan(file);
    assert(incomplete.status ==
           DeliveryFileScanStatus::IncompleteTransaction);
    assert(incomplete.committed_bytes == 0 && incomplete.record_count == 0);

    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None, true);
    assert(writer.is_open() && writer.recovered_incomplete_tail());
    assert(writer.committed_bytes() == 0);
    assert(writer.append(snapshot_begin(5, 10)));
    assert(writer.append(snapshot_instrument(5)));
    assert(writer.append(snapshot_order(5)));
    assert(writer.append(commit(5)));
    assert(InterpretationDeliveryFileScanner::scan(file).status ==
           DeliveryFileScanStatus::Complete);
    std::filesystem::remove(file);
}

void test_torn_record_repairs_to_last_visible_boundary() {
    const auto file = path("-torn.bin");
    std::filesystem::remove(file);
    std::uint64_t committed = 0;
    {
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::None);
        assert(writer.is_open() && writer.append(live(1)));
        committed = writer.committed_bytes();
    }
    const auto second = InterpretationDeliveryRecordCodec::encode(live(2));
    assert(second && second->size() > 4);
    append_raw(file, std::vector<std::uint8_t>{
        second->begin(), second->begin() +
            static_cast<std::ptrdiff_t>(second->size() / 2)});
    const auto incomplete = InterpretationDeliveryFileScanner::scan(file);
    assert(incomplete.status == DeliveryFileScanStatus::IncompleteTail);
    assert(incomplete.committed_bytes == committed);

    InterpretationDeliveryFileWriter repaired(
        file, {}, DeliveryFileSyncMode::None, true);
    assert(repaired.is_open() && repaired.recovered_incomplete_tail());
    assert(repaired.committed_bytes() == committed);
    assert(repaired.append(live(2)));
    std::filesystem::remove(file);
}

void test_corruption_and_visitor_rejection_are_not_repairable() {
    const auto file = path("-corrupt.bin");
    std::filesystem::remove(file);
    {
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::None);
        assert(writer.is_open() && writer.append(live(1)));
    }
    {
        std::fstream bytes(file, std::ios::binary | std::ios::in |
                                    std::ios::out);
        assert(bytes);
        bytes.seekg(static_cast<std::streamoff>(
            InterpretationDeliveryRecordCodec::header_size));
        char value = 0;
        bytes.read(&value, 1);
        value ^= 1;
        bytes.seekp(static_cast<std::streamoff>(
            InterpretationDeliveryRecordCodec::header_size));
        bytes.write(&value, 1);
        assert(bytes);
    }
    const auto corrupt = InterpretationDeliveryFileScanner::scan(file);
    assert(corrupt.status == DeliveryFileScanStatus::Corrupt);
    InterpretationDeliveryFileWriter refused(
        file, {}, DeliveryFileSyncMode::None, true);
    assert(!refused.is_open());
    std::filesystem::remove(file);

    const auto visitor_file = path("-visitor.bin");
    std::filesystem::remove(visitor_file);
    {
        InterpretationDeliveryFileWriter writer(
            visitor_file, {}, DeliveryFileSyncMode::None);
        assert(writer.is_open() && writer.append(live(1)));
    }
    const auto rejected = InterpretationDeliveryFileScanner::scan(
        visitor_file, {}, [](const InterpretationDeliveryRecord&) {
            return false;
        });
    assert(rejected.status == DeliveryFileScanStatus::VisitorRejected);
    std::filesystem::remove(visitor_file);
}

}  // namespace

int main() {
    test_transaction_visibility_and_live_continuity();
    test_streamed_transaction_abort_restores_visible_boundary();
    test_incremental_scan_replay_and_large_snapshot();
    test_visitor_scan_refuses_concurrent_writer();
    test_complete_uncommitted_transaction_is_repaired();
    test_torn_record_repairs_to_last_visible_boundary();
    test_corruption_and_visitor_rejection_are_not_repairable();
    std::cout << "interpretation delivery file tests passed\n";
    return 0;
}
