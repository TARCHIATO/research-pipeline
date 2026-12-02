#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/CompleteSnapshot.h"
#include "core/JournalFile.h"
#include "core/PersistenceBoundaryObserver.h"
#include "core/PortableRuntimePersistence.h"

namespace {

using namespace lob::domain;

std::filesystem::path path_for(const char *name, std::size_t index) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  const auto nonce =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("lob_crash_campaign_" + std::to_string(pid) + "_" +
          std::to_string(nonce) + "_" + name + "_" + std::to_string(index));
}

SourceIdentity source() {
  const auto session = SessionId::from_text("CRASH00001");
  assert(session);
  return {FeedId{1}, ChannelId{1}, *session, TradingDay{20260822}};
}

SourceContext context(std::uint64_t sequence,
                      VenueInstrumentId locate = VenueInstrumentId{7}) {
  return {source(),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          locate,
          VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
  const auto parsed = Price::from(value, 4);
  assert(parsed);
  return *parsed;
}

NormalizedEvent extension(std::uint64_t sequence) {
  AdapterExtensionEvent value{};
  value.type_code = 0xF0;
  value.payload_size = 1;
  value.payload[0] = static_cast<std::byte>(sequence);
  return {context(sequence), value};
}

void remove_snapshot_artifacts(const std::filesystem::path &path) {
  std::filesystem::remove(path);
  std::filesystem::remove(path.string() + ".tmp");
  std::filesystem::remove(path.string() + ".bak.1");
  std::filesystem::remove(path.string() + ".bak.2");
}

#ifndef _WIN32

class ExitAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
  explicit ExitAtBoundary(core::PersistenceBoundary target) : target_(target) {}

  void reached(core::PersistenceBoundary boundary) noexcept override {
    if (boundary == target_)
      ::_exit(exit_code);
  }

  static constexpr int exit_code = 73;

private:
  core::PersistenceBoundary target_;
};

void require_boundary_exit(pid_t child) {
  assert(child > 0);
  int status = 0;
  assert(::waitpid(child, &status, 0) == child);
  assert(WIFEXITED(status));
  assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
}

void test_journal_process_crashes_recover_the_marker_authority() {
  struct Case final {
    core::PersistenceBoundary boundary;
    std::uint64_t expected_sequence;
    bool expected_tail_repair;
  };
  constexpr std::array cases{
      Case{core::PersistenceBoundary::JournalBodyWritten, 0, true},
      Case{core::PersistenceBoundary::JournalBodySynced, 0, true},
      Case{core::PersistenceBoundary::JournalCommitMarkerWritten, 1, false},
      Case{core::PersistenceBoundary::JournalCommitMarkerSynced, 1, false},
  };

  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto journal = path_for("journal", index);
    const auto snapshot = path_for("journal-snapshot", index);
    std::filesystem::remove(journal);
    remove_snapshot_artifacts(snapshot);
    const auto first = extension(1);
    {
      core::journal::JournalFileWriter writer(
          journal.string(), {}, core::journal::JournalSyncMode::Data);
      assert(writer.is_open());
      assert(writer.append(std::span<const NormalizedEvent>{&first, 1}, 0));
    }

    const pid_t child = ::fork();
    if (child == 0) {
      ExitAtBoundary observer(cases[index].boundary);
      core::journal::JournalFileWriter writer(
          journal.string(), {}, core::journal::JournalSyncMode::Data, true,
          &observer);
      if (!writer.is_open())
        ::_exit(90);
      const auto second = extension(2);
      (void)writer.append(std::span<const NormalizedEvent>{&second, 1}, 1);
      ::_exit(91);
    }
    require_boundary_exit(child);

    core::PortablePersistenceConfig config;
    config.snapshot_path = snapshot.string();
    config.journal_path = journal.string();
    config.order_capacity = 16;
    config.state_limits.active_order_capacity = 16;
    config.state_limits.participant_position_capacity = 8;
    config.state_limits.match_capacity = 8;
    config.sync_mode = core::journal::JournalSyncMode::Data;
    auto restarted = core::PortableRuntimePersistence::start(config);
    assert(restarted);
    assert(restarted.status == core::PortableStartupStatus::ReadyFromJournal);
    assert(restarted.state->current_journal_sequence() ==
           cases[index].expected_sequence);
    assert(restarted.state->recovered_incomplete_tail() ==
           cases[index].expected_tail_repair);
    restarted.state.reset();

    const auto scan = core::journal::JournalFileScanner::scan(journal.string());
    assert(scan.status == core::journal::JournalScanStatus::Complete);
    assert(scan.last_journal_sequence == cases[index].expected_sequence);
    std::filesystem::remove(journal);
    remove_snapshot_artifacts(snapshot);
  }
}

void establish_book(LobEngine &engine, protocol::StockDirectory &directory) {
  const char ticker[8] = {'T', 'E', 'S', 'T', ' ', ' ', ' ', ' '};
  const auto *registered = directory.register_instrument(7, ticker, 100, 0);
  assert(registered && registered->internal_instrument_id == 0);
  const NormalizedEvent directory_event{
      context(1),
      InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7},
                               *Symbol::from("TEST"), 4, Quantity{100}}};
  const NormalizedEvent market_open{
      context(2, VenueInstrumentId{0}),
      SessionEvent{SessionEventCode::StartOfMarketHours}};
  const NormalizedEvent add{
      context(3), AddOrderEvent{InstrumentId{0}, OrderId{42}, Side::Buy,
                                Quantity{100}, price(12'500), std::nullopt}};
  assert(engine.apply(directory_event).status() == TransitionStatus::Applied);
  assert(engine.apply(market_open).status() == TransitionStatus::Applied);
  assert(engine.apply(add).status() == TransitionStatus::Applied);
}

void cancel_ten(LobEngine &engine) {
  const NormalizedEvent cancel{context(4),
                               CancelOrderEvent{OrderId{42}, Quantity{10}}};
  assert(engine.apply(cancel).status() == TransitionStatus::Applied);
}

void test_snapshot_process_crashes_leave_an_authoritative_generation() {
  struct Case final {
    core::PersistenceBoundary boundary;
    std::uint64_t expected_sequence;
    std::uint64_t expected_shares;
    bool temporary_expected;
  };
  constexpr std::array cases{
      Case{core::PersistenceBoundary::SnapshotTemporaryWritten, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotTemporarySynced, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotTemporaryClosed, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotBackupsRotated, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotPreviousCopied, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotBackupSynced, 2, 100, true},
      Case{core::PersistenceBoundary::SnapshotPublished, 3, 90, false},
      Case{core::PersistenceBoundary::SnapshotDirectorySynced, 3, 90, false},
  };

  core::CompleteSnapshotLimits limits;
  limits.active_order_capacity = 32;
  limits.participant_position_capacity = 16;
  limits.match_capacity = 16;
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto snapshot = path_for("snapshot", index);
    remove_snapshot_artifacts(snapshot);
    LobEngine engine(32, 32, nullptr, 16, 16);
    protocol::StockDirectory directory;
    establish_book(engine, directory);
    assert(core::CompleteSnapshotFile::write(snapshot.string(), engine,
                                             directory, 2, 2));

    const pid_t child = ::fork();
    if (child == 0) {
      cancel_ten(engine);
      ExitAtBoundary observer(cases[index].boundary);
      (void)core::CompleteSnapshotFile::write(snapshot.string(), engine,
                                              directory, 3, 2, &observer);
      ::_exit(92);
    }
    require_boundary_exit(child);

    auto restored =
        core::CompleteSnapshotFile::restore(snapshot.string(), limits);
    assert(restored);
    assert(restored->journal_sequence == cases[index].expected_sequence);
    assert(restored->engine->get_order_shares(42) ==
           cases[index].expected_shares);
    assert(std::filesystem::exists(snapshot.string() + ".tmp") ==
           cases[index].temporary_expected);

    cancel_ten(engine);
    assert(core::CompleteSnapshotFile::write(snapshot.string(), engine,
                                             directory, 4, 2));
    restored = core::CompleteSnapshotFile::restore(snapshot.string(), limits);
    assert(restored && restored->journal_sequence == 4);
    assert(restored->engine->get_order_shares(42) == 90);
    assert(!std::filesystem::exists(snapshot.string() + ".tmp"));
    remove_snapshot_artifacts(snapshot);
  }
}

#endif

} // namespace

int main() {
#ifndef _WIN32
  test_journal_process_crashes_recover_the_marker_authority();
  test_snapshot_process_crashes_leave_an_authoritative_generation();
#endif
  return 0;
}
