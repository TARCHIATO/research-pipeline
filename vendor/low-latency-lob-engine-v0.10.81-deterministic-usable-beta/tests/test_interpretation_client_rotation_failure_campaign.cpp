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
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRotation.h"
#include "core/PersistenceBoundaryObserver.h"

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
         (std::string("lob_client_auto_rotation_") + campaign + "_" +
          std::to_string(::getpid()) + "_" + std::to_string(nonce) + "_" +
          std::to_string(index))).string();
    return {base, base + ".catalog"};
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path = SegmentedInterpretationDelivery::segment_path(
        base, index);
    assert(path);
    return *path;
}

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 5; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            paths.catalog + ".bak." + std::to_string(index));
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    const auto session = SessionId::from_text("CLIAUTO001");
    assert(session);
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = sequence;
    record.event.record_type = static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        core::InterpretationEventFlag::QualityRecord);
    record.event.feed_id = FeedId{21};
    record.event.channel_id = ChannelId{42};
    record.event.session_id = *session;
    record.event.trading_day = TradingDay{20261006};
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return record;
}

app::InterpretationClientConfig client_config(const Paths& paths) {
    app::InterpretationClientConfig config;
    config.data_socket_path = paths.base + ".missing-data";
    config.control_socket_path = paths.base + ".missing-control";
    config.replay_socket_path = paths.base + ".missing-replay";
    config.poll_timeout_ms = 0;
    config.idle_sleep_ms = 0;
    config.status_interval_ms = 1000;
    config.delivery_segment_base_path = paths.base;
    config.delivery_segment_catalog_path = paths.catalog;
    config.delivery_segment_catalog_retention = 2;
    config.delivery_segment_rotation_bytes = 80;
    config.delivery_segment_rotation_retry_ms = 1;
    config.delivery_segment_rotation_admission_timeout_ms = 100;
    config.delivery_maximum_file_bytes = 1u << 20;
    config.delivery_maximum_record_bytes = 1u << 16;
    config.delivery_sync_mode = app::InterpretationClientFileSyncMode::Full;
    return config;
}

void prepare_authority(const Paths& paths) {
    remove_artifacts(paths);
    DeliverySegmentCatalogCodecLimits limits;
    limits.delivery.maximum_segment_bytes = 1u << 20;
    limits.delivery.file.maximum_file_bytes = 1u << 20;
    limits.delivery.file.record.maximum_record_bytes = 1u << 16;
    const auto initialized = InterpretationDeliverySegmentBootstrap::initialize(
        paths.base, paths.catalog, 2, limits);
    assert(initialized);
    {
        InterpretationDeliveryFileWriter writer(
            initialized.active_path, limits.delivery.file,
            DeliveryFileSyncMode::Full, false);
        assert(writer.is_open());
        assert(writer.append(live(1)));
    }
    const auto identity =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            paths.catalog, limits);
    assert(identity);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        paths.catalog, identity->catalog, 2, nullptr, limits));
}

int run_bounded(
    const app::InterpretationClientConfig& config,
    IPersistenceBoundaryObserver* observer = nullptr) {
    std::atomic_uint32_t checks{0};
    const auto stop = [&] {
        return checks.fetch_add(1, std::memory_order_relaxed) >= 8;
    };
    return app::run_interpretation_client(
        config, stop, {observer});
}

void append_to_active(const Paths& paths, std::uint64_t sequence) {
    const auto selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    InterpretationDeliveryFileWriter writer(
        selected.active_path, {}, DeliveryFileSyncMode::Full);
    assert(writer.is_open());
    assert(writer.append(live(sequence)));
}

void recover_and_converge(
    const Paths& paths, std::uint64_t expected_generation) {
    auto selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation ==
           expected_generation);

    const auto config = client_config(paths);
    assert(run_bounded(config) == 0);
    selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation == 2);
    assert(selected.observed_active->record_count == 0);

    append_to_active(paths, 2);
    assert(run_bounded(config) == 0);
    selected = InterpretationDeliverySegmentAuthority::select_primary(
        paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity->catalog.generation == 3);
    assert(selected.catalog_identity->catalog.segments.size() == 3);
    assert(selected.observed_active->record_count == 0);
    assert(SegmentedInterpretationDelivery::verify(
               paths.base,
               selected.catalog_identity->catalog).status ==
           SegmentedDeliveryStatus::Complete);
    assert(!std::filesystem::exists(paths.catalog + ".tmp"));
}

class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 84;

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
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)run_bounded(client_config(paths), &observer);
            ::_exit(97);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        recover_and_converge(paths, cases[index].expected_generation);
        remove_artifacts(paths);
    }
}

void test_returned_failure_campaign() {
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
        const auto paths = paths_for("returned", index);
        prepare_authority(paths);
        FailOperation observer(cases[index].operation);
        assert(run_bounded(client_config(paths), &observer) == 4);
        assert(observer.triggered());
        recover_and_converge(paths, cases[index].expected_generation);
        remove_artifacts(paths);
    }
}

#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_process_crash_campaign();
    test_returned_failure_campaign();
#endif
    return 0;
}
