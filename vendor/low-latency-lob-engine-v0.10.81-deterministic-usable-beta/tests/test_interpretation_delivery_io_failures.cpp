#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "core/InterpretationDeliveryFile.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

std::string path(std::size_t index) {
    return (std::filesystem::temp_directory_path() /
        ("lob-delivery-io-failure-" + std::to_string(::getpid()) + "-" +
         std::to_string(index))).string();
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVIOFAIL1");
    assert(session);
    return {FeedId{4}, ChannelId{9}, *session, TradingDay{20261003}};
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

class FailOperation final : public IInterpretationDeliveryFileObserver {
public:
    explicit FailOperation(DeliveryFileOperation target) : target_(target) {}

    void reached(DeliveryFileBoundary) noexcept override {}

    bool fail(DeliveryFileOperation operation) noexcept override {
        if (!triggered_ && operation == target_) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    DeliveryFileOperation target_;
    bool triggered_ = false;
};

void seed(const std::string& file) {
    std::filesystem::remove(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None);
    assert(writer.is_open());
    assert(writer.append(snapshot_begin(1, 5)));
    assert(writer.append(snapshot_commit(1)));
}

void expect_complete(const std::string& file, std::uint64_t records,
                     std::uint64_t sequence) {
    const auto scan = InterpretationDeliveryFileScanner::scan(file);
    assert(scan.status == DeliveryFileScanStatus::Complete);
    assert(scan.record_count == records);
    assert(scan.last_kinetic_sequence == sequence);
}

void test_write_and_commit_failures() {
    struct Case final {
        DeliveryFileOperation operation;
        bool transaction;
        std::uint64_t expected_records;
        std::uint64_t expected_sequence;
    };
    constexpr Case cases[] = {
        {DeliveryFileOperation::RecordWrite, false, 2, 5},
        {DeliveryFileOperation::LiveCommitSync, false, 3, 6},
        {DeliveryFileOperation::TransactionCommitSync, true, 4, 5},
        {DeliveryFileOperation::FinalSync, false, 2, 5},
    };
    for (std::size_t index = 0; index < std::size(cases); ++index) {
        const auto file = path(index);
        seed(file);
        FailOperation failure(cases[index].operation);
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::Data, true, &failure);
        assert(writer.is_open());
        if (cases[index].operation == DeliveryFileOperation::FinalSync) {
            assert(!writer.synchronize());
        } else if (cases[index].transaction) {
            assert(writer.append(snapshot_begin(2, 5)));
            assert(!writer.append(snapshot_commit(2)));
        } else {
            assert(!writer.append(live(6)));
        }
        assert(failure.triggered());
        assert(!writer.is_open());
        expect_complete(file, cases[index].expected_records,
                        cases[index].expected_sequence);
        std::filesystem::remove(file);
    }
}

void test_abort_failures_preserve_or_restore_the_previous_boundary() {
    constexpr DeliveryFileOperation operations[] = {
        DeliveryFileOperation::AbortTruncate,
        DeliveryFileOperation::AbortSync,
    };
    for (std::size_t index = 0; index < std::size(operations); ++index) {
        const auto file = path(10 + index);
        seed(file);
        FailOperation failure(operations[index]);
        {
            InterpretationDeliveryFileWriter writer(
                file, {}, DeliveryFileSyncMode::Data, true, &failure);
            assert(writer.is_open());
            assert(writer.append(snapshot_begin(2, 5)));
            assert(!writer.abort_transaction(2));
            assert(!writer.is_open() && failure.triggered());
        }
        const auto failed_scan = InterpretationDeliveryFileScanner::scan(file);
        if (operations[index] == DeliveryFileOperation::AbortTruncate)
            assert(failed_scan.status ==
                   DeliveryFileScanStatus::IncompleteTransaction);
        else
            assert(failed_scan.status == DeliveryFileScanStatus::Complete);
        {
            InterpretationDeliveryFileWriter repaired(
                file, {}, DeliveryFileSyncMode::Data, true);
            assert(repaired.is_open());
        }
        expect_complete(file, 2, 5);
        std::filesystem::remove(file);
    }
}

void create_incomplete_tail(const std::string& file) {
    seed(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None);
    assert(writer.is_open());
    assert(writer.append(snapshot_begin(7, 5)));
}

void test_repair_failures_are_retryable() {
    constexpr DeliveryFileOperation operations[] = {
        DeliveryFileOperation::RepairTruncate,
        DeliveryFileOperation::RepairSync,
    };
    for (std::size_t index = 0; index < std::size(operations); ++index) {
        const auto file = path(20 + index);
        create_incomplete_tail(file);
        FailOperation failure(operations[index]);
        {
            InterpretationDeliveryFileWriter refused(
                file, {}, DeliveryFileSyncMode::Data, true, &failure);
            assert(!refused.is_open() && failure.triggered());
        }
        {
            InterpretationDeliveryFileWriter repaired(
                file, {}, DeliveryFileSyncMode::Data, true);
            assert(repaired.is_open());
        }
        expect_complete(file, 2, 5);
        std::filesystem::remove(file);
    }
}

void test_new_file_durability_failures_refuse_startup() {
    constexpr DeliveryFileOperation operations[] = {
        DeliveryFileOperation::FileCreateSync,
        DeliveryFileOperation::ParentDirectorySync,
    };
    for (std::size_t index = 0; index < std::size(operations); ++index) {
        const auto file = path(30 + index);
        std::filesystem::remove(file);
        FailOperation failure(operations[index]);
        InterpretationDeliveryFileWriter refused(
            file, {}, DeliveryFileSyncMode::Data, true, &failure);
        assert(!refused.is_open() && failure.triggered());
        std::filesystem::remove(file);
    }
}

}  // namespace

int main() {
#ifndef _WIN32
    test_write_and_commit_failures();
    test_abort_failures_preserve_or_restore_the_previous_boundary();
    test_repair_failures_are_retryable();
    test_new_file_durability_failures_refuse_startup();
#endif
    return 0;
}
