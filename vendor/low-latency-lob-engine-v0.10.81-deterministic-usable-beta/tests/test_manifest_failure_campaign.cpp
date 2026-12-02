#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/PersistenceManifest.h"
#include "core/PortableRuntimePersistence.h"

namespace {

using namespace lob::domain;

std::filesystem::path path_for(const char* name, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("lob_manifest_failure_" + std::to_string(pid) + "_" +
            std::to_string(nonce) + "_" + name + "_" +
            std::to_string(index));
}

SourceIdentity source() {
    const auto session = SessionId::from_text("MANFAIL001");
    assert(session);
    return {FeedId{1}, ChannelId{1}, *session, TradingDay{20260822}};
}

SourceContext context(std::uint64_t sequence,
                      VenueInstrumentId locate = VenueInstrumentId{7}) {
    return {source(), FeedSequence{sequence},
            ExchangeTimestamp{sequence * 1000}, std::nullopt, std::nullopt,
            locate, VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
    const auto parsed = Price::from(value, 4);
    assert(parsed);
    return *parsed;
}

void remove_artifacts(const std::filesystem::path& snapshot,
                      const std::filesystem::path& journal) {
    std::filesystem::remove(snapshot);
    std::filesystem::remove(snapshot.string() + ".tmp");
    std::filesystem::remove(snapshot.string() + ".bak.1");
    std::filesystem::remove(snapshot.string() + ".bak.2");
    const auto manifest = snapshot.string() + ".manifest";
    std::filesystem::remove(manifest);
    std::filesystem::remove(manifest + ".tmp");
    std::filesystem::remove(manifest + ".bak.1");
    std::filesystem::remove(manifest + ".bak.2");
    std::filesystem::remove(journal);
}

core::PortablePersistenceConfig config_for(
    const std::filesystem::path& snapshot,
    const std::filesystem::path& journal) {
    core::PortablePersistenceConfig config;
    config.snapshot_path = snapshot.string();
    config.journal_path = journal.string();
    config.order_capacity = 32;
    config.state_limits.active_order_capacity = 32;
    config.state_limits.participant_position_capacity = 16;
    config.state_limits.match_capacity = 16;
    config.sync_mode = core::journal::JournalSyncMode::Data;
    return config;
}

void establish_book(core::PortableRuntimeState& state) {
    const char ticker[8] = {'T', 'E', 'S', 'T', ' ', ' ', ' ', ' '};
    const auto* registered =
        state.directory().register_instrument(7, ticker, 100, 0);
    assert(registered && registered->internal_instrument_id == 0);
    const std::array events{
        NormalizedEvent{
            context(1),
            InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7},
                                     *Symbol::from("TEST"), 4, Quantity{100}}},
        NormalizedEvent{context(2, VenueInstrumentId{0}),
                        SessionEvent{SessionEventCode::StartOfMarketHours}},
        NormalizedEvent{context(3),
                        AddOrderEvent{InstrumentId{0}, OrderId{42}, Side::Buy,
                                      Quantity{100}, price(12'500),
                                      std::nullopt}},
    };
    for (const auto& event : events) {
        assert(state.engine().apply_with_commit(event, state.committer()).status() ==
               TransitionStatus::Applied);
    }
}

core::PersistenceManifest prepare_replacement(
    const std::filesystem::path& snapshot,
    const std::filesystem::path& journal) {
    remove_artifacts(snapshot, journal);
    auto started = core::PortableRuntimePersistence::start(
        config_for(snapshot, journal));
    assert(started);
    establish_book(*started.state);
    assert(started.state->checkpoint(2));
    assert(started.state->checkpoint(2));

    const NormalizedEvent cancel{
        context(4), CancelOrderEvent{OrderId{42}, Quantity{10}}};
    assert(started.state->engine()
               .apply_with_commit(cancel, started.state->committer())
               .status() == TransitionStatus::Applied);
    assert(started.state->current_journal_sequence() == 3);

    core::CompleteSnapshotIdentity identity;
    assert(core::CompleteSnapshotFile::write(
        snapshot.string(), started.state->engine(), started.state->directory(),
        3, 2, nullptr, &identity));
    const auto scan = core::journal::JournalFileScanner::scan(journal.string());
    assert(scan.status == core::journal::JournalScanStatus::Complete);
    assert(scan.last_journal_sequence == 3 && scan.source == source());
    assert(identity.source == source());
    started.state.reset();
    return {3, 4, scan.committed_bytes, *scan.source,
            identity.artifact_digest, scan.committed_digest, std::nullopt};
}

void verify_restart(const std::filesystem::path& snapshot,
                    const std::filesystem::path& journal,
                    bool expected_backup) {
    auto restarted = core::PortableRuntimePersistence::start(
        config_for(snapshot, journal));
    assert(restarted);
    assert(restarted.status ==
           core::PortableStartupStatus::ReadyFromSnapshotAndJournal);
    assert(restarted.state->restored_from_backup() == expected_backup);
    assert(restarted.state->current_journal_sequence() == 3);
    assert(restarted.state->engine().get_order_shares(42) == 90);
    assert(restarted.state->checkpoint(2));
    restarted.state.reset();

    restarted = core::PortableRuntimePersistence::start(
        config_for(snapshot, journal));
    assert(restarted && !restarted.state->restored_from_backup());
    assert(restarted.state->engine().get_order_shares(42) == 90);
    restarted.state.reset();
    assert(!std::filesystem::exists(snapshot.string() + ".manifest.tmp"));
}

class FailOperation final : public core::IPersistenceBoundaryObserver {
public:
    explicit FailOperation(core::PersistenceOperation target) : target_(target) {}

    void reached(core::PersistenceBoundary) noexcept override {}
    bool fail(core::PersistenceOperation operation) noexcept override {
        if (!triggered_ && operation == target_) {
            triggered_ = true;
            return true;
        }
        return false;
    }
    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    core::PersistenceOperation target_;
    bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(core::PersistenceBoundary target) : target_(target) {}

    void reached(core::PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }
    static constexpr int exit_code = 74;

private:
    core::PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        core::PersistenceBoundary boundary;
        bool expected_backup;
    };
    constexpr std::array cases{
        Case{core::PersistenceBoundary::ManifestTemporaryWritten, true},
        Case{core::PersistenceBoundary::ManifestTemporarySynced, true},
        Case{core::PersistenceBoundary::ManifestTemporaryClosed, true},
        Case{core::PersistenceBoundary::ManifestBackupsRotated, true},
        Case{core::PersistenceBoundary::ManifestPreviousCopied, true},
        Case{core::PersistenceBoundary::ManifestBackupSynced, true},
        Case{core::PersistenceBoundary::ManifestPublished, false},
        Case{core::PersistenceBoundary::ManifestDirectorySynced, false},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto snapshot = path_for("crash.snapshot", index);
        const auto journal = path_for("crash.journal", index);
        const auto manifest = prepare_replacement(snapshot, journal);
        const pid_t child = ::fork();
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)core::PersistenceManifestFile::write(
                snapshot.string() + ".manifest", manifest, 2, &observer);
            ::_exit(90);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) &&
               WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_restart(snapshot, journal, cases[index].expected_backup);
        remove_artifacts(snapshot, journal);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        core::PersistenceOperation operation;
        bool expected_backup;
    };
    constexpr std::array cases{
        Case{core::PersistenceOperation::ManifestTemporaryWrite, true},
        Case{core::PersistenceOperation::ManifestTemporarySync, true},
        Case{core::PersistenceOperation::ManifestTemporaryClose, true},
        Case{core::PersistenceOperation::ManifestBackupRotationRename, true},
        Case{core::PersistenceOperation::ManifestPreviousCopy, true},
        Case{core::PersistenceOperation::ManifestBackupSync, true},
        Case{core::PersistenceOperation::ManifestBackupClose, true},
        Case{core::PersistenceOperation::ManifestPublishRename, true},
        Case{core::PersistenceOperation::ManifestDirectorySync, false},
        Case{core::PersistenceOperation::ManifestDirectoryClose, false},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto snapshot = path_for("io.snapshot", index);
        const auto journal = path_for("io.journal", index);
        const auto manifest = prepare_replacement(snapshot, journal);
        FailOperation failure(cases[index].operation);
        assert(!core::PersistenceManifestFile::write(
            snapshot.string() + ".manifest", manifest, 2, &failure));
        assert(failure.triggered());
        verify_restart(snapshot, journal, cases[index].expected_backup);
        remove_artifacts(snapshot, journal);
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
