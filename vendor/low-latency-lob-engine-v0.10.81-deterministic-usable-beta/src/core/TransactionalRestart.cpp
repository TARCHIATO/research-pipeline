#include "core/TransactionalRestart.h"

#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core {
namespace {

using namespace lob::domain;

class SharedJournalLease final {
public:
  explicit SharedJournalLease(const std::string &path) noexcept {
#ifndef _WIN32
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    struct stat state{};
    if (fd_ < 0 || ::fstat(fd_, &state) != 0 || !S_ISREG(state.st_mode) ||
        ::flock(fd_, LOCK_SH | LOCK_NB) != 0) {
      close();
    }
#else
    (void)path;
#endif
  }

  ~SharedJournalLease() { close(); }
  SharedJournalLease(const SharedJournalLease &) = delete;
  SharedJournalLease &operator=(const SharedJournalLease &) = delete;

  [[nodiscard]] bool acquired() const noexcept { return fd_ >= 0; }

private:
  void close() noexcept {
#ifndef _WIN32
    if (fd_ >= 0) {
      (void)::flock(fd_, LOCK_UN);
      (void)::close(fd_);
      fd_ = -1;
    }
#endif
  }

  int fd_ = -1;
};

TransactionalRestartResult
failure(RestartStatus status, const journal::JournalScanResult &scan = {},
        std::optional<std::uint64_t> sequence = std::nullopt,
        ErrorCode error = ErrorCode::None) {
  TransactionalRestartResult result;
  result.status = status;
  result.journal_scan = scan;
  result.failed_journal_sequence = sequence;
  result.transition_error = error;
  return result;
}

TransactionalRestartResult segmented_failure(
    RestartStatus status,
    std::optional<journal::SegmentedJournalScanResult> scan = std::nullopt,
    std::optional<std::uint64_t> sequence = std::nullopt,
    ErrorCode error = ErrorCode::None) {
  TransactionalRestartResult result;
  result.status = status;
  result.segmented_journal_scan = std::move(scan);
  result.failed_journal_sequence = sequence;
  result.transition_error = error;
  return result;
}

char trading_state(TradingStatus status) noexcept {
  switch (status) {
  case TradingStatus::Halted:
    return 'H';
  case TradingStatus::Trading:
    return 'T';
  case TradingStatus::Paused:
    return 'P';
  case TradingStatus::QuotationOnly:
    return 'Q';
  case TradingStatus::Unknown:
    return 0;
  }
  return 0;
}

std::optional<InstrumentId>
instrument_id(const EventPayload &payload) noexcept {
  return std::visit(
      [](const auto &value) -> std::optional<InstrumentId> {
        using Value = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Value, InstrumentDirectoryEvent> ||
                      std::is_same_v<Value, TradingStatusEvent> ||
                      std::is_same_v<Value, AddOrderEvent> ||
                      std::is_same_v<Value, TradeEvent> ||
                      std::is_same_v<Value, CrossTradeEvent> ||
                      std::is_same_v<Value, ImbalanceEvent> ||
                      std::is_same_v<Value, ReferencePriceEvent> ||
                      std::is_same_v<Value, MarketParticipantPositionEvent> ||
                      std::is_same_v<Value, IpoQuotingPeriodEvent> ||
                      std::is_same_v<Value, AuctionCollarEvent> ||
                      std::is_same_v<Value, OperationalHaltEvent> ||
                      std::is_same_v<Value, DirectListingPriceDiscoveryEvent>) {
          return value.instrument_id;
        } else if constexpr (std::is_same_v<Value, RegulatoryStatusEvent>) {
          return value.instrument_id;
        } else {
          return std::nullopt;
        }
      },
      payload);
}

bool update_directory(const NormalizedEvent &event,
                      protocol::StockDirectory &directory) {
  if (const auto *value =
          std::get_if<InstrumentDirectoryEvent>(&event.payload)) {
    if (!event.context.venue_instrument_id ||
        *event.context.venue_instrument_id != value->venue_instrument_id ||
        value->symbol.view().empty() || value->symbol.size() > 8 ||
        value->round_lot_size.value() >
            std::numeric_limits<std::uint32_t>::max())
      return false;
    char ticker[8] = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    std::memcpy(ticker, value->symbol.view().data(), value->symbol.size());
    const auto locate = value->venue_instrument_id.value();
    const auto *existing = directory.find(locate);
    const char existing_state = existing ? existing->trading_state : 0;
    if (existing &&
        (existing->internal_instrument_id != value->instrument_id.value() ||
         existing->round_lot_size != value->round_lot_size.value() ||
         std::memcmp(existing->ticker, ticker, sizeof(ticker)) != 0)) {
      return false;
    }
    const auto *registered = directory.register_instrument(
        locate, ticker,
        static_cast<std::uint32_t>(value->round_lot_size.value()),
        existing_state);
    return registered &&
           registered->internal_instrument_id == value->instrument_id.value();
  }

  const auto id = instrument_id(event.payload);
  if (id && event.context.venue_instrument_id) {
    const auto *known =
        directory.find(event.context.venue_instrument_id->value());
    if (!known || known->internal_instrument_id != id->value())
      return false;
  }
  if (const auto *value = std::get_if<TradingStatusEvent>(&event.payload)) {
    if (!event.context.venue_instrument_id)
      return false;
    const char state = trading_state(value->status);
    if (state == 0)
      return false;
    directory.update_trading_state(event.context.venue_instrument_id->value(),
                                   state);
  }
  return true;
}

bool directory_consistent(const LobEngine &engine,
                          const protocol::StockDirectory &directory) {
  std::vector<LobEngine::SnapshotInstrument> instruments;
  engine.for_each_snapshot_record(
      [&](const auto &instrument) { instruments.push_back(instrument); },
      [](const auto &) {});
  if (instruments.size() != engine.instrument_count() ||
      directory.known_instrument_count() != instruments.size())
    return false;
  bool valid = true;
  directory.for_each_known([&](std::uint32_t, const auto &info) {
    if (!valid || info.internal_instrument_id >= instruments.size()) {
      valid = false;
      return;
    }
    const auto &instrument = instruments[info.internal_instrument_id];
    std::uint64_t ticker = 0;
    std::memcpy(&ticker, info.ticker, sizeof(ticker));
    if (instrument.stock_id != info.internal_instrument_id ||
        instrument.ticker != ticker ||
        instrument.round_lot_size != info.round_lot_size ||
        instrument.trading_state != info.trading_state)
      valid = false;
  });
  return valid;
}

bool same_scan(const journal::JournalScanResult &left,
               const journal::JournalScanResult &right) noexcept {
  return left.status == right.status &&
         left.decode_error == right.decode_error &&
         left.file_bytes == right.file_bytes &&
         left.committed_bytes == right.committed_bytes &&
         left.batch_count == right.batch_count &&
         left.event_count == right.event_count &&
         left.first_journal_sequence == right.first_journal_sequence &&
         left.last_journal_sequence == right.last_journal_sequence &&
         left.source == right.source &&
         left.committed_digest == right.committed_digest &&
         left.requested_prefix_digest == right.requested_prefix_digest &&
         left.requested_prefix_last_journal_sequence ==
             right.requested_prefix_last_journal_sequence;
}

TransactionalRestartResult
replay_journal(const std::string &journal_path,
               const journal::JournalFileLimits &journal_limits,
               std::unique_ptr<LobEngine> engine,
               std::unique_ptr<protocol::StockDirectory> directory,
               std::optional<std::uint64_t> cutover_sequence,
               std::optional<SourceIdentity> restored_source,
               std::optional<std::uint64_t> required_first_sequence,
               const PersistenceManifest *manifest) {
  const auto requested_prefix = manifest
                                    ? std::optional<std::uint64_t>{
                                          manifest->journal_committed_bytes}
                                    : std::nullopt;
  const auto scan = journal::JournalFileScanner::scan(
      journal_path, journal_limits, {}, requested_prefix);
  if (scan.status != journal::JournalScanStatus::Complete) {
    return failure(RestartStatus::JournalInvalid, scan);
  }
  if (manifest != nullptr &&
      (scan.committed_bytes < manifest->journal_committed_bytes ||
       scan.requested_prefix_digest != manifest->journal_prefix_digest ||
       scan.requested_prefix_last_journal_sequence !=
           manifest->snapshot_journal_sequence ||
       scan.source != manifest->source)) {
    return failure(RestartStatus::ManifestMismatch, scan);
  }
  if (scan.source && restored_source && *scan.source != *restored_source) {
    return failure(RestartStatus::SourceMismatch, scan);
  }
  if (required_first_sequence && scan.first_journal_sequence &&
      *scan.first_journal_sequence != *required_first_sequence) {
    return failure(RestartStatus::CutoverMismatch, scan);
  }
  if (cutover_sequence && scan.last_journal_sequence) {
    if (*scan.last_journal_sequence < *cutover_sequence ||
        (*cutover_sequence != std::numeric_limits<std::uint64_t>::max() &&
         scan.first_journal_sequence &&
         *scan.first_journal_sequence > *cutover_sequence + 1)) {
      return failure(RestartStatus::CutoverMismatch, scan);
    }
  }
  const bool has_post_cutover_events =
      cutover_sequence && scan.last_journal_sequence &&
      *scan.last_journal_sequence > *cutover_sequence;
  if (has_post_cutover_events && engine->validity() == StateValidity::Closed) {
    return failure(RestartStatus::CutoverMismatch, scan);
  }

  std::uint64_t applied = 0;
  std::uint64_t ignored = 0;
  std::uint64_t skipped = 0;
  std::optional<std::uint64_t> failed_sequence;
  ErrorCode transition_error = ErrorCode::None;
  RestartStatus replay_failure = RestartStatus::Restored;
  const auto replay_scan = journal::JournalFileScanner::scan(
      journal_path, journal_limits, [&](const auto &batch) {
        for (std::size_t index = 0; index < batch.events.size(); ++index) {
          const std::uint64_t sequence = batch.first_journal_sequence + index;
          if (cutover_sequence && sequence <= *cutover_sequence) {
            ++skipped;
            continue;
          }
          const auto &event = batch.events[index];
          if (!update_directory(event, *directory)) {
            replay_failure = RestartStatus::DirectoryMismatch;
            failed_sequence = sequence;
            return false;
          }
          const auto transition = engine->apply(event);
          const bool accepted =
              transition.status() == TransitionStatus::Applied ||
              (transition.status() == TransitionStatus::Ignored &&
               event.kind() == EventKind::AdapterExtension);
          if (!accepted) {
            replay_failure = RestartStatus::ApplyRejected;
            failed_sequence = sequence;
            transition_error = transition.error();
            return false;
          }
          if (transition.status() == TransitionStatus::Applied)
            ++applied;
          else
            ++ignored;
        }
        return true;
      }, requested_prefix);
  if (replay_scan.status != journal::JournalScanStatus::Complete) {
    if (replay_failure != RestartStatus::Restored) {
      return failure(replay_failure, scan, failed_sequence, transition_error);
    }
    return failure(RestartStatus::JournalInvalid, replay_scan);
  }
  if (!same_scan(scan, replay_scan)) {
    return failure(RestartStatus::JournalInvalid, replay_scan);
  }

  const auto digest = engine->state_digest();
  if (!digest || !engine->check_consistency().valid() ||
      !directory_consistent(*engine, *directory)) {
    return failure(RestartStatus::FinalValidationFailed, scan);
  }
  RestartedState state;
  state.engine = std::move(engine);
  state.directory = std::move(directory);
  state.snapshot_journal_sequence = cutover_sequence.value_or(0);
  state.last_journal_sequence =
      scan.last_journal_sequence.value_or(cutover_sequence.value_or(0));
  state.journal_events_skipped = skipped;
  state.journal_events_applied = applied;
  state.journal_events_ignored = ignored;
  state.state_digest = *digest;
  state.source = scan.source ? scan.source : restored_source;

  TransactionalRestartResult result;
  result.status = RestartStatus::Restored;
  result.state = std::move(state);
  result.journal_scan = scan;
  return result;
}

} // namespace

TransactionalRestartResult TransactionalRestart::restore(
    const std::string &snapshot_path, const std::string &journal_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::JournalFileLimits &journal_limits,
    const PersistenceManifest *manifest) {
  // Segmented manifests require catalog selection and multi-segment leases;
  // routing them through the single-file scanner would discard their authority.
  if (manifest != nullptr && manifest->segment_catalog) {
    return failure(RestartStatus::ManifestMismatch);
  }
  SharedJournalLease lease(journal_path);
  if (!lease.acquired())
    return failure(RestartStatus::JournalInvalid);
  auto snapshot = CompleteSnapshotFile::restore(snapshot_path, snapshot_limits);
  if (!snapshot)
    return failure(RestartStatus::SnapshotInvalid);
  if (manifest != nullptr &&
      (snapshot->journal_sequence != manifest->snapshot_journal_sequence ||
       manifest->next_journal_sequence !=
           manifest->snapshot_journal_sequence + 1 ||
       snapshot->source != manifest->source ||
       snapshot->artifact_digest != manifest->snapshot_artifact_digest)) {
    return failure(RestartStatus::ManifestMismatch);
  }
  return replay_journal(
      journal_path, journal_limits, std::move(snapshot->engine),
      std::move(snapshot->directory), snapshot->journal_sequence,
      snapshot->source, std::nullopt, manifest);
}

TransactionalRestartResult TransactionalRestart::restore_segmented(
    const std::string &snapshot_path, const PersistenceManifest &manifest,
    const journal::JournalSegmentCatalogIdentity &catalog_identity,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits) {
  if (!manifest.segment_catalog ||
      manifest.snapshot_journal_sequence ==
          std::numeric_limits<std::uint64_t>::max() ||
      manifest.next_journal_sequence !=
          manifest.snapshot_journal_sequence + 1) {
    return segmented_failure(RestartStatus::ManifestMismatch);
  }
  auto snapshot = CompleteSnapshotFile::restore(snapshot_path, snapshot_limits);
  if (!snapshot)
    return segmented_failure(RestartStatus::SnapshotInvalid);
  if (snapshot->journal_sequence != manifest.snapshot_journal_sequence ||
      snapshot->source != manifest.source ||
      snapshot->artifact_digest != manifest.snapshot_artifact_digest) {
    return segmented_failure(RestartStatus::ManifestMismatch);
  }

  std::uint64_t applied = 0;
  std::uint64_t ignored = 0;
  std::uint64_t skipped = 0;
  std::optional<std::uint64_t> failed_sequence;
  ErrorCode transition_error = ErrorCode::None;
  RestartStatus replay_failure = RestartStatus::Restored;
  const auto replay = journal::SegmentedJournalScanner::replay(
      manifest, catalog_identity, journal_base_path,
      [&](const auto &batch) {
        for (std::size_t index = 0; index < batch.events.size(); ++index) {
          const std::uint64_t sequence =
              batch.first_journal_sequence + index;
          if (sequence <= snapshot->journal_sequence) {
            ++skipped;
            continue;
          }
          if (snapshot->engine->validity() == StateValidity::Closed) {
            replay_failure = RestartStatus::CutoverMismatch;
            failed_sequence = sequence;
            return false;
          }
          const auto &event = batch.events[index];
          if (!update_directory(event, *snapshot->directory)) {
            replay_failure = RestartStatus::DirectoryMismatch;
            failed_sequence = sequence;
            return false;
          }
          const auto transition = snapshot->engine->apply(event);
          const bool accepted =
              transition.status() == TransitionStatus::Applied ||
              (transition.status() == TransitionStatus::Ignored &&
               event.kind() == EventKind::AdapterExtension);
          if (!accepted) {
            replay_failure = RestartStatus::ApplyRejected;
            failed_sequence = sequence;
            transition_error = transition.error();
            return false;
          }
          if (transition.status() == TransitionStatus::Applied)
            ++applied;
          else
            ++ignored;
        }
        return true;
      },
      journal_limits);

  if (replay_failure != RestartStatus::Restored) {
    return segmented_failure(replay_failure, replay, failed_sequence,
                             transition_error);
  }
  if (!replay) {
    const auto status =
        replay.status == journal::SegmentedJournalStatus::CatalogInvalid ||
                replay.status ==
                    journal::SegmentedJournalStatus::ManifestMismatch
            ? RestartStatus::ManifestMismatch
            : RestartStatus::JournalInvalid;
    return segmented_failure(status, replay);
  }
  if (!replay.last_journal_sequence ||
      *replay.last_journal_sequence < snapshot->journal_sequence) {
    return segmented_failure(RestartStatus::CutoverMismatch, replay);
  }

  const auto digest = snapshot->engine->state_digest();
  if (!digest || !snapshot->engine->check_consistency().valid() ||
      !directory_consistent(*snapshot->engine, *snapshot->directory)) {
    return segmented_failure(RestartStatus::FinalValidationFailed, replay);
  }
  RestartedState state;
  state.engine = std::move(snapshot->engine);
  state.directory = std::move(snapshot->directory);
  state.snapshot_journal_sequence = snapshot->journal_sequence;
  state.last_journal_sequence = *replay.last_journal_sequence;
  state.journal_events_skipped = skipped;
  state.journal_events_applied = applied;
  state.journal_events_ignored = ignored;
  state.state_digest = *digest;
  state.source = replay.source ? replay.source : snapshot->source;

  TransactionalRestartResult result;
  result.status = RestartStatus::Restored;
  result.state = std::move(state);
  result.segmented_journal_scan = replay;
  return result;
}

TransactionalRestartResult TransactionalRestart::restore_journal(
    const std::string &journal_path, const CompleteSnapshotLimits &state_limits,
    std::uint64_t required_first_journal_sequence,
    const journal::JournalFileLimits &journal_limits) {
  if (state_limits.active_order_capacity == 0) {
    return failure(RestartStatus::ConfigurationInvalid);
  }
  SharedJournalLease lease(journal_path);
  if (!lease.acquired())
    return failure(RestartStatus::JournalInvalid);
  auto engine = std::make_unique<LobEngine>(
      state_limits.active_order_capacity, state_limits.active_order_capacity,
      nullptr, state_limits.participant_position_capacity,
      state_limits.match_capacity);
  auto directory = std::make_unique<protocol::StockDirectory>();
  return replay_journal(journal_path, journal_limits, std::move(engine),
                        std::move(directory), std::nullopt, std::nullopt,
                        required_first_journal_sequence, nullptr);
}

} // namespace core
