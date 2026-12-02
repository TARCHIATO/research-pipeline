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
#include "core/InterpretationDeliveryCatalogChainAuthority.h"
#include "core/InterpretationDeliveryFile.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

#ifndef _WIN32

enum class Route : std::uint8_t {
    WithinEpoch,
    EpochTransition,
};

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
};

Paths paths_for(const char* campaign, Route route, std::size_t index) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_async_chain_failure_") + campaign + "_" +
          (route == Route::WithinEpoch ? "within_" : "epoch_") +
          std::to_string(::getpid()) + "_" + std::to_string(nonce) + "_" +
          std::to_string(index))).string();
    return {root + ".delivery", root + ".catalog", root + ".chain"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto value = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(value);
    return *value;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch,
    std::uint64_t generation) {
    const auto value =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(value);
    return *value;
}

void cleanup(const Paths& paths) {
    for (std::uint64_t index = 0; index != 5; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 4; ++epoch) {
        for (std::uint64_t generation = 1; generation != 7; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
            std::filesystem::remove(path + ".bak.1");
            std::filesystem::remove(path + ".bak.2");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.chain);
    std::filesystem::remove(paths.chain + ".tmp");
    std::filesystem::remove(paths.chain + ".bak.1");
    std::filesystem::remove(paths.chain + ".bak.2");
}

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 2;
    result.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return result;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("ASYNCCHN02");
    assert(session);
    return {FeedId{15}, ChannelId{31}, *session, TradingDay{20261008}};
}

InterpretationDeliveryRecord record(std::uint64_t sequence) {
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::LiveEvent;
    value.event.kinetic_sequence = sequence;
    value.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event.event_type = 0xff;
    value.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.event.feed_id = source().feed_id;
    value.event.channel_id = source().channel_id;
    value.event.session_id = source().session_id;
    value.event.trading_day = source().trading_day;
    value.event.validity = value.event.validity_before =
        value.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

InterpretationEvent event(std::uint64_t sequence) {
    return record(sequence).event;
}

DeliverySegmentDescriptor create_segment(
    const Paths& paths, std::uint64_t index, std::uint64_t sequence,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record(sequence)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, index), index, state, previous);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    return *inspected.descriptor;
}

DeliverySegmentCatalogIdentity publish_catalog(
    const std::string& path, DeliverySegmentCatalog catalog) {
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path, catalog, 1, nullptr, limits().catalog));
    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path, limits().catalog);
    assert(restored);
    return *restored;
}

void seed(const Paths& paths, Route route) {
    cleanup(paths);
    const auto historical_segment = create_segment(
        paths, 0, 100, DeliverySegmentState::Sealed);
    DeliverySegmentDescriptor first_active;
    DeliverySegmentDescriptor final_active;
    if (route == Route::WithinEpoch) {
        final_active = create_segment(
            paths, 1, 101, DeliverySegmentState::Active,
            historical_segment.content_digest);
    } else {
        first_active = create_segment(
            paths, 1, 101, DeliverySegmentState::Sealed,
            historical_segment.content_digest);
        final_active = create_segment(
            paths, 2, 102, DeliverySegmentState::Active,
            first_active.content_digest);
    }
    const auto historical = publish_catalog(
        catalog_path(paths, 0, 2), {2, {historical_segment}});
    const auto active = route == Route::WithinEpoch
        ? publish_catalog(catalog_path(paths, 1, 3), {3, {final_active}})
        : publish_catalog(
              catalog_path(paths, 1, 3),
              {3, {first_active, final_active}});
    const auto active_count = route == Route::WithinEpoch ? 1U : 2U;
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1,
        1,
        active_count,
        3,
        active.artifact_digest,
        historical.artifact_digest,
    };
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
}

AsyncInterpretationDeliveryFileSink::Config sink_config(
    const DeliveryCatalogChainAuthoritySelection& selected) {
    AsyncInterpretationDeliveryFileSink::Config result;
    result.path = selected.active_segment_path;
    result.queue = {8, 8};
    result.file.maximum_transaction_records = 8;
    result.sync_mode = DeliveryFileSyncMode::Full;
    result.initial_segment_catalog_segments =
        selected.catalog_identities.back().catalog.segments.size();
    result.segment_catalog_capacity = 2;
    return result;
}

bool wait_for(const auto& predicate) {
    for (std::size_t attempt = 0; attempt != 1000; ++attempt) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

void assert_route(
    const AsyncDeliveryChainRotationResult& result, Route route) {
    assert(result);
    assert(result.kind == (route == Route::WithinEpoch
        ? AsyncDeliveryChainRotationKind::WithinEpoch
        : AsyncDeliveryChainRotationKind::EpochTransition));
}

void verify_resume_and_converge(
    const Paths& paths, Route route,
    std::uint64_t expected_generation) {
    auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity->chain.generation == expected_generation);
    if (expected_generation == 5) {
        AsyncInterpretationDeliveryFileSink sink(sink_config(selected));
        assert(sink.ready());
        const auto completed = sink.rotate_chained_segment(
            paths.delivery, paths.catalogs, paths.chain, 2, limits());
        assert_route(completed, route);
        sink.close();
        selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(selected);
    }
    assert(selected.chain_identity->chain.generation == 6);
    if (route == Route::WithinEpoch) {
        assert(selected.chain_identity->chain.active_epoch_index == 1);
        assert(selected.catalog_identities.size() == 2);
        assert(selected.active_segment_path == segment_path(paths, 2));
    } else {
        assert(selected.chain_identity->chain.active_epoch_index == 2);
        assert(selected.catalog_identities.size() == 3);
        assert(selected.active_segment_path == segment_path(paths, 3));
    }

    const auto resumed_sequence =
        route == Route::WithinEpoch ? 102U : 103U;
    {
        AsyncInterpretationDeliveryFileSink sink(sink_config(selected));
        assert(sink.ready());
        assert(sink.persisted_records() == 0);
        assert(sink.live_event(event(resumed_sequence)));
        assert(wait_for([&] { return sink.persisted_records() == 1; }));
        assert(!sink.failed());
    }
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.observed_active->record_count == 1);
    assert(selected.observed_active->last_kinetic_sequence ==
           resumed_sequence);
}

class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    ExitAtBoundary(PersistenceBoundary target, std::size_t occurrence)
        : target_(target), occurrence_(occurrence) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary != target_) return;
        ++seen_;
        if (seen_ == occurrence_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 77;

private:
    PersistenceBoundary target_;
    std::size_t occurrence_;
    std::size_t seen_ = 0;
};

class FailNthOperation final : public IPersistenceBoundaryObserver {
public:
    FailNthOperation(PersistenceOperation target, std::size_t occurrence)
        : target_(target), occurrence_(occurrence) {}

    void reached(PersistenceBoundary) noexcept override {}

    bool fail(PersistenceOperation operation) noexcept override {
        if (operation != target_) return false;
        ++seen_;
        if (!triggered_ && seen_ == occurrence_) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    PersistenceOperation target_;
    std::size_t occurrence_;
    std::size_t seen_ = 0;
    bool triggered_ = false;
};

void child_rotation(
    const Paths& paths, PersistenceBoundary boundary,
    std::size_t occurrence) {
    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    AsyncInterpretationDeliveryFileSink sink(sink_config(selected));
    assert(sink.ready());
    ExitAtBoundary observer(boundary, occurrence);
    (void)sink.rotate_chained_segment(
        paths.delivery, paths.catalogs, paths.chain, 2, limits(), 5000,
        &observer);
    ::_exit(90);
}

struct CrashCase final {
    PersistenceBoundary boundary;
    std::size_t occurrence;
    std::uint64_t expected_generation;
};

template <std::size_t N>
void run_crash_campaign(
    Route route, const std::array<CrashCase, N>& cases) {
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", route, index);
        seed(paths, route);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0)
            child_rotation(
                paths, cases[index].boundary, cases[index].occurrence);
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_resume_and_converge(
            paths, route, cases[index].expected_generation);
        cleanup(paths);
    }
}

void test_process_crash_campaigns() {
    constexpr std::array within{
        CrashCase{PersistenceBoundary::DeliveryAsyncAdmissionClosed, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryAsyncWorkerDrained, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryAsyncWriterReleased, 1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationSuccessorPrepared,
            1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationCatalogPrepared,
            1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationGraphVerified,
            1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationChainCommitted,
            1, 6},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationAuthorityVerified,
            1, 6},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncSuccessorReopened, 1, 6},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncWorkerRestarted, 1, 6},
    };
    constexpr std::array epoch{
        CrashCase{PersistenceBoundary::DeliveryAsyncAdmissionClosed, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryAsyncWorkerDrained, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryAsyncWriterReleased, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryEpochSuccessorPrepared, 1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryEpochSealedCatalogPrepared, 1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryEpochNextCatalogPrepared, 1, 5},
        CrashCase{
            PersistenceBoundary::DeliveryEpochPreparedGraphVerified, 1, 5},
        CrashCase{PersistenceBoundary::DeliveryEpochChainCommitted, 1, 6},
        CrashCase{PersistenceBoundary::DeliveryEpochAuthorityVerified, 1, 6},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncSuccessorReopened, 1, 6},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncWorkerRestarted, 1, 6},
    };
    run_crash_campaign(Route::WithinEpoch, within);
    run_crash_campaign(Route::EpochTransition, epoch);
}

struct IoCase final {
    PersistenceOperation operation;
    std::size_t occurrence;
    std::uint64_t expected_generation;
};

template <std::size_t N>
void run_io_campaign(Route route, const std::array<IoCase, N>& cases) {
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", route, index);
        seed(paths, route);
        const auto selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(selected);
        FailNthOperation observer(
            cases[index].operation, cases[index].occurrence);
        {
            AsyncInterpretationDeliveryFileSink sink(sink_config(selected));
            assert(sink.ready());
            const auto result = sink.rotate_chained_segment(
                paths.delivery, paths.catalogs, paths.chain, 2, limits(),
                5000, &observer);
            assert(!result);
            assert(result.status ==
                   AsyncDeliveryRotationStatus::StorageRotationFailed);
            assert(observer.triggered());
            assert(sink.failed());
            assert(!sink.ready());
        }
        verify_resume_and_converge(
            paths, route, cases[index].expected_generation);
        cleanup(paths);
    }
}

constexpr std::array common_successor_failures{
    IoCase{PersistenceOperation::DeliverySuccessorCreate, 1, 5},
    IoCase{PersistenceOperation::DeliverySuccessorSync, 1, 5},
    IoCase{PersistenceOperation::DeliverySuccessorClose, 1, 5},
    IoCase{PersistenceOperation::DeliverySuccessorDirectorySync, 1, 5},
    IoCase{PersistenceOperation::DeliverySuccessorDirectoryClose, 1, 5},
};

constexpr std::array common_chain_failures{
    IoCase{PersistenceOperation::DeliveryChainTemporaryWrite, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainTemporarySync, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainTemporaryClose, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainBackupRotationRename, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainPreviousCopy, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainBackupSync, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainBackupClose, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainPublishRename, 1, 5},
    IoCase{PersistenceOperation::DeliveryChainDirectorySync, 1, 6},
    IoCase{PersistenceOperation::DeliveryChainDirectoryClose, 1, 6},
};

void test_returned_io_failure_campaigns() {
    constexpr std::array within_catalog{
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 1, 5},
    };
    run_io_campaign(Route::WithinEpoch, common_successor_failures);
    run_io_campaign(Route::WithinEpoch, within_catalog);
    run_io_campaign(Route::WithinEpoch, common_chain_failures);

    constexpr std::array epoch_catalogs{
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 1, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 2, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 2, 5},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 2, 5},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 2, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 2, 5},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 2, 5},
    };
    run_io_campaign(Route::EpochTransition, common_successor_failures);
    run_io_campaign(Route::EpochTransition, epoch_catalogs);
    run_io_campaign(Route::EpochTransition, common_chain_failures);
}

#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_process_crash_campaigns();
    test_returned_io_failure_campaigns();
#endif
    return 0;
}
