#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryFile.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

#ifndef _WIN32

std::string path(std::size_t index) {
    return (std::filesystem::temp_directory_path() /
        ("lob-delivery-crash-" + std::to_string(::getpid()) + "-" +
         std::to_string(index))).string();
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVCRASH01");
    assert(session);
    return {FeedId{5}, ChannelId{10}, *session, TradingDay{20261003}};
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

class ExitAtBoundary final : public IInterpretationDeliveryFileObserver {
public:
    ExitAtBoundary(DeliveryFileBoundary target, std::uint32_t occurrence)
        : target_(target), occurrence_(occurrence) {}

    void reached(DeliveryFileBoundary boundary) noexcept override {
        if (boundary == target_ && ++seen_ == occurrence_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 74;

private:
    DeliveryFileBoundary target_;
    std::uint32_t occurrence_ = 1;
    std::uint32_t seen_ = 0;
};

void require_boundary_exit(pid_t child) {
    assert(child > 0);
    int status = 0;
    assert(::waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status));
    assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
}

void seed(const std::string& file) {
    std::filesystem::remove(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::Data);
    assert(writer.is_open());
    assert(writer.append(snapshot_begin(1, 5)));
    assert(writer.append(snapshot_commit(1)));
}

enum class Action : std::uint8_t { Live, TransactionCommit, Abort };

void run_child(const std::string& file, DeliveryFileBoundary boundary,
               std::uint32_t occurrence, Action action) {
    const auto child = ::fork();
    if (child == 0) {
        ExitAtBoundary observer(boundary, occurrence);
        InterpretationDeliveryFileWriter writer(
            file, {}, DeliveryFileSyncMode::Data, true, &observer);
        if (!writer.is_open()) ::_exit(90);
        if (action == Action::Live) {
            (void)writer.append(live(6));
        } else {
            if (!writer.append(snapshot_begin(2, 5))) ::_exit(91);
            if (action == Action::TransactionCommit)
                (void)writer.append(snapshot_commit(2));
            else
                (void)writer.abort_transaction(2);
        }
        ::_exit(92);
    }
    require_boundary_exit(child);
}

void test_record_commit_and_abort_crashes() {
    struct Case final {
        DeliveryFileBoundary boundary;
        std::uint32_t occurrence;
        Action action;
        std::uint64_t expected_records;
        std::uint64_t expected_sequence;
        bool expected_repair;
    };
    constexpr Case cases[] = {
        {DeliveryFileBoundary::RecordWritten, 1, Action::Live, 3, 6, false},
        {DeliveryFileBoundary::LiveCommitted, 1, Action::Live, 3, 6, false},
        {DeliveryFileBoundary::RecordWritten, 1,
         Action::TransactionCommit, 2, 5, true},
        {DeliveryFileBoundary::RecordWritten, 2,
         Action::TransactionCommit, 4, 5, false},
        {DeliveryFileBoundary::TransactionCommitted, 1,
         Action::TransactionCommit, 4, 5, false},
        {DeliveryFileBoundary::TransactionTruncated, 1,
         Action::Abort, 2, 5, false},
        {DeliveryFileBoundary::TransactionAborted, 1,
         Action::Abort, 2, 5, false},
    };

    for (std::size_t index = 0; index < std::size(cases); ++index) {
        const auto file = path(index);
        seed(file);
        run_child(file, cases[index].boundary, cases[index].occurrence,
                  cases[index].action);
        {
            InterpretationDeliveryFileWriter recovered(
                file, {}, DeliveryFileSyncMode::Data, true);
            assert(recovered.is_open());
            assert(recovered.recovered_incomplete_tail() ==
                   cases[index].expected_repair);
        }
        const auto scan = InterpretationDeliveryFileScanner::scan(file);
        assert(scan.status == DeliveryFileScanStatus::Complete);
        assert(scan.record_count == cases[index].expected_records);
        assert(scan.last_kinetic_sequence == cases[index].expected_sequence);
        std::filesystem::remove(file);
    }
}

void create_incomplete_tail(const std::string& file) {
    seed(file);
    InterpretationDeliveryFileWriter writer(
        file, {}, DeliveryFileSyncMode::None);
    assert(writer.is_open());
    assert(writer.append(snapshot_begin(8, 5)));
}

void test_crashes_during_tail_repair_are_idempotent() {
    constexpr DeliveryFileBoundary boundaries[] = {
        DeliveryFileBoundary::TailRepairTruncated,
        DeliveryFileBoundary::TailRepaired,
    };
    for (std::size_t index = 0; index < std::size(boundaries); ++index) {
        const auto file = path(20 + index);
        create_incomplete_tail(file);
        const auto child = ::fork();
        if (child == 0) {
            ExitAtBoundary observer(boundaries[index], 1);
            InterpretationDeliveryFileWriter writer(
                file, {}, DeliveryFileSyncMode::Data, true, &observer);
            ::_exit(writer.is_open() ? 93 : 94);
        }
        require_boundary_exit(child);
        {
            InterpretationDeliveryFileWriter recovered(
                file, {}, DeliveryFileSyncMode::Data, true);
            assert(recovered.is_open());
        }
        const auto scan = InterpretationDeliveryFileScanner::scan(file);
        assert(scan.status == DeliveryFileScanStatus::Complete);
        assert(scan.record_count == 2);
        assert(scan.last_kinetic_sequence == 5);
        std::filesystem::remove(file);
    }
}

#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_record_commit_and_abort_crashes();
    test_crashes_during_tail_repair_are_idempotent();
#endif
    return 0;
}
