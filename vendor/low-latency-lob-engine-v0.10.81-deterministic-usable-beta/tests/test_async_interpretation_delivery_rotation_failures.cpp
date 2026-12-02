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
#include <thread>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationDeliverySegmentAuthority.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

#ifndef _WIN32

struct Paths final {
    std::string base;
    std::string catalog;
};

Paths paths_for(const char* campaign, std::size_t index) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_async_delivery_rotation_") + campaign + "_" +
          std::to_string(::getpid()) + "_" + std::to_string(nonce) + "_" +
          std::to_string(index))).string();
    return {base, base + ".catalog"};
}

SourceIdentity source() {
    const auto session = SessionId::from_text("ASYNCFLT01");
    assert(session);
    return {FeedId{12}, ChannelId{24}, *session, TradingDay{20261004}};
}

InterpretationSnapshotHeader snapshot_header() {
    InterpretationSnapshotHeader header{};
    header.source = source();
    header.last_kinetic_sequence = 5;
    header.validity = StateValidity::Valid;
    return header;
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

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

AsyncInterpretationDeliveryFileSink::Config sink_config(
    const std::string& path) {
    AsyncInterpretationDeliveryFileSink::Config config;
    config.path = path;
    config.queue = {8, 8};
    config.file.maximum_transaction_records = 8;
    config.sync_mode = DeliveryFileSyncMode::Full;
    return config;
}

bool wait_for(const auto& predicate) {
    for (std::size_t attempt = 0; attempt != 1000; ++attempt) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            paths.catalog + ".bak." + std::to_string(index));
}

void prepare_authority(const Paths& paths) {
    remove_artifacts(paths);
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths.base, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        InterpretationDeliveryRecord begin{};
        begin.type = DeliveryRecordType::SnapshotBegin;
        begin.transaction_id = 41;
        begin.snapshot_header = snapshot_header();
        InterpretationDeliveryRecord commit{};
        commit.type = DeliveryRecordType::SnapshotCommit;
        commit.transaction_id = 41;
        InterpretationDeliveryRecord live{};
        live.type = DeliveryRecordType::LiveEvent;
        live.event = event(6);
        assert(writer.append(begin));
        assert(writer.append(commit));
        assert(writer.append(live));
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

void recover_resume_and_rotate(
    const Paths& paths, std::uint64_t expected_generation) {
    auto selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation ==
           expected_generation);
    const auto initial_records = selected.observed_active->record_count;
    {
        AsyncInterpretationDeliveryFileSink sink(
            sink_config(selected.active_path));
        assert(sink.ready());
        assert(sink.persisted_records() == initial_records);
        assert(sink.live_event(event(8)));
        assert(wait_for([&] {
            return sink.persisted_records() == initial_records + 1;
        }));
        assert(!sink.failed());
    }

    selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation ==
           expected_generation);
    assert(selected.observed_active->last_kinetic_sequence == 8);
    const auto rotated = InterpretationDeliverySegmentRotation::rotate(
        paths.base, paths.catalog, 2);
    assert(rotated);
    assert(rotated.published_catalog->catalog.generation ==
           expected_generation + 1);
    const auto verified = SegmentedInterpretationDelivery::verify(
        paths.base, rotated.published_catalog->catalog);
    assert(verified.status == SegmentedDeliveryStatus::Complete);
    assert(verified.segments_verified ==
           rotated.published_catalog->catalog.segments.size());
    assert(!std::filesystem::exists(paths.catalog + ".tmp"));
}

class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 83;

private:
    PersistenceBoundary target_;
};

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

void exercise_child_rotation(
    const Paths& paths, PersistenceBoundary boundary) {
    AsyncInterpretationDeliveryFileSink sink(
        sink_config(segment_path(paths.base, 0)));
    assert(sink.ready());
    assert(sink.live_event(event(7)));
    assert(wait_for([&] { return sink.persisted_records() == 4; }));
    ExitAtBoundary observer(boundary);
    (void)sink.rotate_segment(paths.base, paths.catalog, 2, {}, 5000,
                              &observer);
    ::_exit(96);
}

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliveryAsyncAdmissionClosed, 1},
        Case{PersistenceBoundary::DeliveryAsyncWorkerDrained, 1},
        Case{PersistenceBoundary::DeliveryAsyncWriterReleased, 1},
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
        Case{PersistenceBoundary::DeliveryAsyncSuccessorReopened, 2},
        Case{PersistenceBoundary::DeliveryAsyncWorkerRestarted, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", index);
        prepare_authority(paths);
        const auto child = ::fork();
        assert(child >= 0);
        if (child == 0)
            exercise_child_rotation(paths, cases[index].boundary);
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        recover_resume_and_rotate(paths, cases[index].expected_generation);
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
        prepare_authority(paths);
        FailOperation observer(cases[index].operation);
        {
            AsyncInterpretationDeliveryFileSink sink(
                sink_config(segment_path(paths.base, 0)));
            assert(sink.ready());
            assert(sink.live_event(event(7)));
            assert(wait_for([&] { return sink.persisted_records() == 4; }));
            const auto result = sink.rotate_segment(
                paths.base, paths.catalog, 2, {}, 5000, &observer);
            assert(!result);
            assert(result.status ==
                   AsyncDeliveryRotationStatus::StorageRotationFailed);
            assert(observer.triggered());
            assert(sink.failed());
            assert(!sink.ready());
        }
        recover_resume_and_rotate(paths, cases[index].expected_generation);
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
