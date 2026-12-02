#ifdef NDEBUG
#undef NDEBUG
#endif

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string base;
    std::string catalog;
};

Paths paths_for(const char* campaign, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_delivery_rotation_failure_") + campaign + "_" +
          std::to_string(pid) + "_" + std::to_string(nonce) + "_" +
          std::to_string(index))).string();
    return {base, base + ".catalog"};
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVFLT0001");
    assert(session);
    return {FeedId{9}, ChannelId{17}, *session, TradingDay{20261004}};
}

InterpretationDeliveryRecord snapshot_begin() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = 31;
    record.snapshot_header.source = source();
    record.snapshot_header.last_kinetic_sequence = 10;
    record.snapshot_header.validity = StateValidity::Valid;
    return record;
}

InterpretationDeliveryRecord snapshot_commit() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = 31;
    return record;
}

InterpretationDeliveryRecord live() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = 11;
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
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 3; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            paths.catalog + ".bak." + std::to_string(index));
}

void prepare_old_authority(const Paths& paths) {
    remove_artifacts(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(snapshot_begin()));
        assert(writer.append(snapshot_commit()));
        assert(writer.append(live()));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths.base, 0), 0, DeliverySegmentState::Active);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    const DeliverySegmentCatalog catalog{1, {*inspected.descriptor}};
    assert(InterpretationDeliverySegmentCatalogFile::write(
        paths.catalog, catalog, 2));
    assert(InterpretationDeliverySegmentCatalogFile::write(
        paths.catalog, catalog, 2));
}

void verify_authority_and_retry(
    const Paths& paths, std::uint64_t expected_generation) {
    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore(paths.catalog);
    assert(restored);
    assert(restored->generation == expected_generation);
    const auto verification = SegmentedInterpretationDelivery::verify(
        paths.base, *restored);
    assert(verification.status == SegmentedDeliveryStatus::Complete);
    assert(verification.segments_verified == restored->segments.size());
    if (expected_generation == 1) {
        const auto retry = InterpretationDeliverySegmentRotation::rotate(
            paths.base, paths.catalog);
        assert(retry);
        assert(retry.published_catalog->catalog.generation == 2);
    } else {
        const auto retry = InterpretationDeliverySegmentRotation::rotate(
            paths.base, paths.catalog);
        assert(!retry);
        assert(retry.status ==
               DeliverySegmentRotationStatus::ActiveSegmentEmpty);
    }
    assert(!std::filesystem::exists(paths.catalog + ".tmp"));
}

class FailOperation final : public IPersistenceBoundaryObserver {
public:
    explicit FailOperation(PersistenceOperation target) : target_(target) {}

    void reached(PersistenceBoundary) noexcept override {}

    bool fail(PersistenceOperation operation) noexcept override {
        if (!triggered_ && operation == target_) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    PersistenceOperation target_;
    bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 79;

private:
    PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliverySuccessorCreated, 1},
        Case{PersistenceBoundary::DeliverySuccessorSynced, 1},
        Case{PersistenceBoundary::DeliverySuccessorClosed, 1},
        Case{PersistenceBoundary::DeliverySuccessorDirectorySynced, 1},
        Case{PersistenceBoundary::DeliveryCatalogTemporaryWritten, 1},
        Case{PersistenceBoundary::DeliveryCatalogTemporarySynced, 1},
        Case{PersistenceBoundary::DeliveryCatalogTemporaryClosed, 1},
        Case{PersistenceBoundary::DeliveryCatalogBackupsRotated, 1},
        Case{PersistenceBoundary::DeliveryCatalogPreviousCopied, 1},
        Case{PersistenceBoundary::DeliveryCatalogBackupSynced, 1},
        Case{PersistenceBoundary::DeliveryCatalogPublished, 2},
        Case{PersistenceBoundary::DeliveryCatalogDirectorySynced, 2},
        Case{PersistenceBoundary::DeliveryRotationCatalogPublished, 2},
        Case{PersistenceBoundary::DeliveryRotationVerified, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", index);
        prepare_old_authority(paths);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliverySegmentRotation::rotate(
                paths.base, paths.catalog, 2, {}, &observer);
            ::_exit(91);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_authority_and_retry(paths, cases[index].expected_generation);
        remove_artifacts(paths);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        PersistenceOperation operation;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceOperation::DeliverySuccessorCreate, 1},
        Case{PersistenceOperation::DeliverySuccessorSync, 1},
        Case{PersistenceOperation::DeliverySuccessorClose, 1},
        Case{PersistenceOperation::DeliverySuccessorDirectorySync, 1},
        Case{PersistenceOperation::DeliverySuccessorDirectoryClose, 1},
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, 1},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupRotationRename, 1},
        Case{PersistenceOperation::DeliveryCatalogPreviousCopy, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupSync, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupClose, 1},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, 1},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, 2},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", index);
        prepare_old_authority(paths);
        FailOperation observer(cases[index].operation);
        const auto result = InterpretationDeliverySegmentRotation::rotate(
            paths.base, paths.catalog, 2, {}, &observer);
        assert(!result);
        assert(observer.triggered());
        verify_authority_and_retry(paths, cases[index].expected_generation);
        remove_artifacts(paths);
    }
}
#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_process_crash_campaign();
    test_returned_io_failure_campaign();
#endif
    return 0;
}
