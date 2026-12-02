#ifdef NDEBUG
#undef NDEBUG
#endif

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryCatalogChainBootstrap.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

#ifndef _WIN32

enum class BootstrapMode : std::uint8_t { Fresh, Migration };

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
    std::string legacy;
};

Paths paths_for(
    const char* campaign, BootstrapMode mode, std::size_t index) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_chain_bootstrap_failure_") + campaign + "_" +
          (mode == BootstrapMode::Fresh ? "fresh_" : "migration_") +
          std::to_string(index) + "_" + std::to_string(::getpid()) + "_" +
          std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalogs", root + ".chain",
            root + ".legacy"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto value = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(value);
    return *value;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch, std::uint64_t generation) {
    const auto value =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(value);
    return *value;
}

void cleanup(const Paths& paths) {
    for (std::uint64_t index = 0; index != 3; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t generation = 1; generation != 4; ++generation) {
        const auto path = catalog_path(paths, 0, generation);
        std::filesystem::remove(path);
        std::filesystem::remove(path + ".tmp");
        std::filesystem::remove(path + ".bak.1");
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    for (const auto& base : {paths.chain, paths.legacy}) {
        std::filesystem::remove(base);
        std::filesystem::remove(base + ".tmp");
        std::filesystem::remove(base + ".bak.1");
        std::filesystem::remove(base + ".bak.2");
    }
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

InterpretationDeliveryRecord record(std::uint64_t sequence) {
    const auto session = SessionId::from_text("CHNBOOTF01");
    assert(session);
    InterpretationDeliveryRecord value{};
    value.type = DeliveryRecordType::LiveEvent;
    value.event.kinetic_sequence = sequence;
    value.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event.event_type = 0xff;
    value.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.event.feed_id = FeedId{17};
    value.event.channel_id = ChannelId{41};
    value.event.session_id = *session;
    value.event.trading_day = TradingDay{20261008};
    value.event.validity = value.event.validity_before =
        value.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

DeliverySegmentCatalogIdentity seed_legacy(const Paths& paths) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, 0), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(record(100)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, 0), 0, DeliverySegmentState::Active);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        paths.legacy, {1, {*inspected.descriptor}}, 2, nullptr,
        limits().catalog));
    const auto identity =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            paths.legacy, limits().catalog);
    assert(identity);
    return *identity;
}

std::optional<DeliverySegmentCatalogIdentity> prepare(
    const Paths& paths, BootstrapMode mode) {
    cleanup(paths);
    if (mode == BootstrapMode::Migration) return seed_legacy(paths);
    return std::nullopt;
}

void verify_and_converge(
    const Paths& paths, BootstrapMode mode, bool expected_committed,
    const std::optional<DeliverySegmentCatalogIdentity>& legacy) {
    auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(static_cast<bool>(selected) == expected_committed);
    if (legacy) {
        const auto restored =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                paths.legacy, limits().catalog);
        assert(restored == legacy);
    }

    const auto retry =
        InterpretationDeliveryCatalogChainBootstrap::initialize(
            paths.delivery, paths.catalogs, paths.chain,
            mode == BootstrapMode::Migration ? paths.legacy : std::string{},
            2, limits());
    assert(retry);
    assert(retry.status ==
           (expected_committed
                ? DeliveryCatalogChainBootstrapStatus::ExistingAuthority
                : mode == BootstrapMode::Migration
                    ? DeliveryCatalogChainBootstrapStatus::Migrated
                    : DeliveryCatalogChainBootstrapStatus::Initialized));
    selected = InterpretationDeliveryCatalogChainAuthority::select_primary(
        paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity->chain.generation == 1);
    assert(selected.catalog_identities.size() == 1);
    assert(selected.active_catalog_path == catalog_path(paths, 0, 1));
    assert(selected.active_segment_path == segment_path(paths, 0));
    assert(selected.observed_active->record_count ==
           (mode == BootstrapMode::Migration ? 1 : 0));
    if (mode == BootstrapMode::Migration)
        assert(selected.observed_active->last_kinetic_sequence == 100);
    assert(!std::filesystem::exists(paths.chain + ".tmp"));
    assert(!std::filesystem::exists(catalog_path(paths, 0, 1) + ".tmp"));
    if (legacy) {
        const auto restored =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                paths.legacy, limits().catalog);
        assert(restored == legacy);
    }
}

class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 74;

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

struct CrashCase final {
    PersistenceBoundary boundary;
    bool committed;
};

constexpr std::array common_crash_cases{
    CrashCase{PersistenceBoundary::DeliveryCatalogTemporaryWritten, false},
    CrashCase{PersistenceBoundary::DeliveryCatalogTemporarySynced, false},
    CrashCase{PersistenceBoundary::DeliveryCatalogTemporaryClosed, false},
    CrashCase{PersistenceBoundary::DeliveryCatalogBackupsRotated, false},
    CrashCase{PersistenceBoundary::DeliveryCatalogPublished, false},
    CrashCase{PersistenceBoundary::DeliveryCatalogDirectorySynced, false},
    CrashCase{PersistenceBoundary::DeliveryChainBootstrapCatalogPrepared, false},
    CrashCase{PersistenceBoundary::DeliveryChainBootstrapGraphVerified, false},
    CrashCase{PersistenceBoundary::DeliveryChainTemporaryWritten, false},
    CrashCase{PersistenceBoundary::DeliveryChainTemporarySynced, false},
    CrashCase{PersistenceBoundary::DeliveryChainTemporaryClosed, false},
    CrashCase{PersistenceBoundary::DeliveryChainBackupsRotated, false},
    CrashCase{PersistenceBoundary::DeliveryChainPublished, true},
    CrashCase{PersistenceBoundary::DeliveryChainDirectorySynced, true},
    CrashCase{PersistenceBoundary::DeliveryChainBootstrapChainCommitted, true},
    CrashCase{PersistenceBoundary::DeliveryChainBootstrapAuthorityVerified, true},
};

constexpr std::array fresh_crash_cases{
    CrashCase{PersistenceBoundary::DeliverySuccessorCreated, false},
    CrashCase{PersistenceBoundary::DeliverySuccessorSynced, false},
    CrashCase{PersistenceBoundary::DeliverySuccessorClosed, false},
    CrashCase{PersistenceBoundary::DeliverySuccessorDirectorySynced, false},
};

void run_crash_cases(
    BootstrapMode mode, std::span<const CrashCase> cases,
    std::size_t index_offset) {
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", mode, index + index_offset);
        const auto legacy = prepare(paths, mode);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliveryCatalogChainBootstrap::initialize(
                paths.delivery, paths.catalogs, paths.chain,
                mode == BootstrapMode::Migration
                    ? paths.legacy : std::string{},
                2, limits(), &observer);
            ::_exit(90);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_and_converge(paths, mode, cases[index].committed, legacy);
        cleanup(paths);
    }
}

void test_process_crash_campaign() {
    run_crash_cases(BootstrapMode::Fresh, fresh_crash_cases, 0);
    run_crash_cases(
        BootstrapMode::Fresh, common_crash_cases, fresh_crash_cases.size());
    run_crash_cases(BootstrapMode::Migration, common_crash_cases, 0);
}

struct IoCase final {
    PersistenceOperation operation;
    bool committed;
};

constexpr std::array common_io_cases{
    IoCase{PersistenceOperation::DeliveryCatalogTemporaryWrite, false},
    IoCase{PersistenceOperation::DeliveryCatalogTemporarySync, false},
    IoCase{PersistenceOperation::DeliveryCatalogTemporaryClose, false},
    IoCase{PersistenceOperation::DeliveryCatalogPublishRename, false},
    IoCase{PersistenceOperation::DeliveryCatalogDirectorySync, false},
    IoCase{PersistenceOperation::DeliveryCatalogDirectoryClose, false},
    IoCase{PersistenceOperation::DeliveryChainTemporaryWrite, false},
    IoCase{PersistenceOperation::DeliveryChainTemporarySync, false},
    IoCase{PersistenceOperation::DeliveryChainTemporaryClose, false},
    IoCase{PersistenceOperation::DeliveryChainPublishRename, false},
    IoCase{PersistenceOperation::DeliveryChainDirectorySync, true},
    IoCase{PersistenceOperation::DeliveryChainDirectoryClose, true},
};

constexpr std::array fresh_io_cases{
    IoCase{PersistenceOperation::DeliverySuccessorCreate, false},
    IoCase{PersistenceOperation::DeliverySuccessorSync, false},
    IoCase{PersistenceOperation::DeliverySuccessorClose, false},
    IoCase{PersistenceOperation::DeliverySuccessorDirectorySync, false},
    IoCase{PersistenceOperation::DeliverySuccessorDirectoryClose, false},
};

void run_io_cases(
    BootstrapMode mode, std::span<const IoCase> cases,
    std::size_t index_offset) {
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", mode, index + index_offset);
        const auto legacy = prepare(paths, mode);
        FailOperation observer(cases[index].operation);
        const auto result =
            InterpretationDeliveryCatalogChainBootstrap::initialize(
                paths.delivery, paths.catalogs, paths.chain,
                mode == BootstrapMode::Migration
                    ? paths.legacy : std::string{},
                2, limits(), &observer);
        assert(!result);
        assert(observer.triggered());
        verify_and_converge(paths, mode, cases[index].committed, legacy);
        cleanup(paths);
    }
}

void test_returned_io_failure_campaign() {
    run_io_cases(BootstrapMode::Fresh, fresh_io_cases, 0);
    run_io_cases(
        BootstrapMode::Fresh, common_io_cases, fresh_io_cases.size());
    run_io_cases(BootstrapMode::Migration, common_io_cases, 0);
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
