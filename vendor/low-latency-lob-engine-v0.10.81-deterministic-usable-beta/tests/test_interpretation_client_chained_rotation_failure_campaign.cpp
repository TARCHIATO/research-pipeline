#ifdef NDEBUG
#undef NDEBUG
#endif

#include <array>
#include <atomic>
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

#include "app/InterpretationClientRuntime.h"
#include "core/InterpretationDeliveryCatalogChainAuthority.h"
#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"
#include "core/PersistenceBoundaryObserver.h"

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
         (std::string("lob_client_chain_failure_") + campaign + "_" +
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
    for (std::uint64_t index = 0; index != 6; ++index)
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
    result.catalog.delivery.maximum_segment_bytes = 1u << 20;
    result.catalog.delivery.file.maximum_file_bytes = 1u << 20;
    result.catalog.delivery.file.record.maximum_record_bytes = 1u << 16;
    return result;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("CLCHAIN002");
    assert(session);
    return {FeedId{19}, ChannelId{44}, *session, TradingDay{20261008}};
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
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

app::InterpretationClientConfig client_config(const Paths& paths) {
    app::InterpretationClientConfig config;
    config.data_socket_path = paths.delivery + ".missing-data";
    config.control_socket_path = paths.delivery + ".missing-control";
    config.replay_socket_path = paths.delivery + ".missing-replay";
    config.poll_timeout_ms = 0;
    config.idle_sleep_ms = 0;
    config.status_interval_ms = 1000;
    config.delivery_segment_base_path = paths.delivery;
    config.delivery_catalog_base_path = paths.catalogs;
    config.delivery_catalog_chain_path = paths.chain;
    config.delivery_catalog_chain_retention = 2;
    config.delivery_segment_catalog_maximum_segments = 2;
    config.delivery_segment_rotation_bytes = 80;
    config.delivery_segment_rotation_retry_ms = 1;
    config.delivery_segment_rotation_admission_timeout_ms = 100;
    config.delivery_maximum_file_bytes = 1u << 20;
    config.delivery_maximum_record_bytes = 1u << 16;
    config.delivery_sync_mode = app::InterpretationClientFileSyncMode::Full;
    return config;
}

int run_bounded(
    const app::InterpretationClientConfig& config,
    IPersistenceBoundaryObserver* observer = nullptr) {
    std::atomic_uint32_t checks{0};
    const auto stop = [&] {
        return checks.fetch_add(1, std::memory_order_relaxed) >= 8;
    };
    return app::run_interpretation_client(config, stop, {observer});
}

DeliveryCatalogChainAuthoritySelection select(const Paths& paths) {
    const auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    return selected;
}

void append_to_active(const Paths& paths, std::uint64_t sequence) {
    const auto selected = select(paths);
    InterpretationDeliveryFileWriter writer(
        selected.active_segment_path, limits().catalog.delivery.file,
        DeliveryFileSyncMode::Full);
    assert(writer.is_open());
    assert(writer.append(live(sequence)));
}

void seed(const Paths& paths, Route route) {
    cleanup(paths);
    const auto initialized = InterpretationDeliveryCatalogChainBootstrap::
        initialize(paths.delivery, paths.catalogs, paths.chain, {}, 2,
                   limits());
    assert(initialized);
    append_to_active(paths, 100);
    if (route == Route::EpochTransition) {
        const auto rotated =
            InterpretationDeliveryCatalogChainRotationTransaction::execute(
                paths.delivery, paths.catalogs, paths.chain, 2, limits());
        assert(rotated);
        append_to_active(paths, 101);
    }
    auto selected = select(paths);
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, selected.chain_identity->chain, 2, nullptr, limits().chain));
    selected = select(paths);
    assert(selected.chain_identity->chain.generation ==
           (route == Route::WithinEpoch ? 1 : 2));
    assert(selected.chain_identity->chain.active_segment_count ==
           (route == Route::WithinEpoch ? 1 : 2));
}

void recover_and_converge(
    const Paths& paths, Route route,
    std::uint64_t expected_generation) {
    auto selected = select(paths);
    assert(selected.chain_identity->chain.generation == expected_generation);

    const auto config = client_config(paths);
    assert(run_bounded(config) == 0);
    selected = select(paths);
    const auto committed_generation =
        route == Route::WithinEpoch ? 2U : 3U;
    assert(selected.chain_identity->chain.generation == committed_generation);
    if (route == Route::WithinEpoch) {
        assert(selected.chain_identity->chain.active_epoch_index == 0);
        assert(selected.catalog_identities.size() == 1);
        assert(selected.chain_identity->chain.active_segment_count == 2);
        assert(selected.active_segment_path == segment_path(paths, 1));
    } else {
        assert(selected.chain_identity->chain.active_epoch_index == 1);
        assert(selected.catalog_identities.size() == 2);
        assert(selected.chain_identity->chain.active_segment_count == 1);
        assert(selected.active_segment_path == segment_path(paths, 2));
    }
    assert(selected.observed_active->record_count == 0);

    append_to_active(
        paths, route == Route::WithinEpoch ? 101U : 102U);
    assert(run_bounded(config) == 0);
    selected = select(paths);
    assert(selected.chain_identity->chain.generation ==
           committed_generation + 1);
    assert(selected.chain_identity->chain.active_epoch_index == 1);
    assert(selected.catalog_identities.size() == 2);
    if (route == Route::WithinEpoch) {
        assert(selected.chain_identity->chain.active_segment_count == 1);
        assert(selected.active_segment_path == segment_path(paths, 2));
    } else {
        assert(selected.chain_identity->chain.active_segment_count == 2);
        assert(selected.active_segment_path == segment_path(paths, 3));
    }
    assert(selected.observed_active->record_count == 0);
    assert(!std::filesystem::exists(paths.chain + ".tmp"));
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

    static constexpr int exit_code = 85;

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
        const auto child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(
                cases[index].boundary, cases[index].occurrence);
            (void)run_bounded(client_config(paths), &observer);
            ::_exit(97);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        recover_and_converge(
            paths, route, cases[index].expected_generation);
        cleanup(paths);
    }
}

void test_process_crash_campaigns() {
    constexpr std::array within{
        CrashCase{PersistenceBoundary::DeliveryAsyncAdmissionClosed, 1, 1},
        CrashCase{PersistenceBoundary::DeliveryAsyncWorkerDrained, 1, 1},
        CrashCase{PersistenceBoundary::DeliveryAsyncWriterReleased, 1, 1},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationSuccessorPrepared,
            1, 1},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationCatalogPrepared,
            1, 1},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationGraphVerified,
            1, 1},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationChainCommitted,
            1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryChainRotationAuthorityVerified,
            1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncSuccessorReopened, 1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncWorkerRestarted, 1, 2},
    };
    constexpr std::array epoch{
        CrashCase{PersistenceBoundary::DeliveryAsyncAdmissionClosed, 1, 2},
        CrashCase{PersistenceBoundary::DeliveryAsyncWorkerDrained, 1, 2},
        CrashCase{PersistenceBoundary::DeliveryAsyncWriterReleased, 1, 2},
        CrashCase{PersistenceBoundary::DeliveryEpochSuccessorPrepared, 1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryEpochSealedCatalogPrepared, 1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryEpochNextCatalogPrepared, 1, 2},
        CrashCase{
            PersistenceBoundary::DeliveryEpochPreparedGraphVerified, 1, 2},
        CrashCase{PersistenceBoundary::DeliveryEpochChainCommitted, 1, 3},
        CrashCase{PersistenceBoundary::DeliveryEpochAuthorityVerified, 1, 3},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncSuccessorReopened, 1, 3},
        CrashCase{
            PersistenceBoundary::DeliveryAsyncWorkerRestarted, 1, 3},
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
        FailNthOperation observer(
            cases[index].operation, cases[index].occurrence);
        assert(run_bounded(client_config(paths), &observer) == 4);
        assert(observer.triggered());
        recover_and_converge(
            paths, route, cases[index].expected_generation);
        cleanup(paths);
    }
}

constexpr std::array common_successor_failures{
    IoCase{PersistenceOperation::DeliverySuccessorCreate, 1, 0},
    IoCase{PersistenceOperation::DeliverySuccessorSync, 1, 0},
    IoCase{PersistenceOperation::DeliverySuccessorClose, 1, 0},
    IoCase{PersistenceOperation::DeliverySuccessorDirectorySync, 1, 0},
    IoCase{PersistenceOperation::DeliverySuccessorDirectoryClose, 1, 0},
};

constexpr std::array common_chain_failures{
    IoCase{PersistenceOperation::DeliveryChainTemporaryWrite, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainTemporarySync, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainTemporaryClose, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainBackupRotationRename, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainPreviousCopy, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainBackupSync, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainBackupClose, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainPublishRename, 1, 0},
    IoCase{PersistenceOperation::DeliveryChainDirectorySync, 1, 1},
    IoCase{PersistenceOperation::DeliveryChainDirectoryClose, 1, 1},
};

template <std::size_t N>
std::array<IoCase, N> generations(
    const std::array<IoCase, N>& input, std::uint64_t old_generation,
    std::uint64_t new_generation) {
    auto result = input;
    for (auto& item : result)
        item.expected_generation = item.expected_generation == 0
            ? old_generation : new_generation;
    return result;
}

void test_returned_io_failure_campaigns() {
    constexpr std::array within_catalog{
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1, 1},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 1, 1},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 1, 1},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 1, 1},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 1, 1},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 1, 1},
    };
    run_io_campaign(
        Route::WithinEpoch, generations(common_successor_failures, 1, 2));
    run_io_campaign(Route::WithinEpoch, within_catalog);
    run_io_campaign(
        Route::WithinEpoch, generations(common_chain_failures, 1, 2));

    constexpr std::array epoch_catalogs{
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 1, 2},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, 2, 2},
        IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, 2, 2},
        IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, 2, 2},
        IoCase{PersistenceOperation::DeliveryCatalogPublishRename, 2, 2},
        IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, 2, 2},
        IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, 2, 2},
    };
    run_io_campaign(
        Route::EpochTransition,
        generations(common_successor_failures, 2, 3));
    run_io_campaign(Route::EpochTransition, epoch_catalogs);
    run_io_campaign(
        Route::EpochTransition, generations(common_chain_failures, 2, 3));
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
