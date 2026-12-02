#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "app/Runtime.h"
#include "app/RuntimeConfig.h"
#include "core/PortableRuntimePersistence.h"
#include "sim/ScenarioDsl.h"
#include "sim/ScenarioPcap.h"

namespace {

void require(bool condition) {
  if (!condition)
    std::abort();
}

std::filesystem::path path_for(const char *suffix) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  const auto nonce =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("lob_portable_runtime_cycle_" + std::to_string(pid) + "_" +
          std::to_string(nonce) + "_" + suffix);
}

void remove_artifacts(const std::filesystem::path &snapshot,
                      const std::filesystem::path &journal) {
  std::filesystem::remove(snapshot);
  std::filesystem::remove(snapshot.string() + ".bak.1");
  std::filesystem::remove(snapshot.string() + ".bak.2");
  std::filesystem::remove(snapshot.string() + ".manifest");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.1");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.2");
  std::filesystem::remove(journal);
}

void write_capture(const std::filesystem::path &path, std::string_view source) {
  const auto scenario = lob::sim::parse_scenario(source);
  require(static_cast<bool>(scenario));
  const auto capture = lob::sim::encode_scenario_pcap(
      scenario.scenario, lob::sim::default_pcap_config());
  require(static_cast<bool>(capture));
  require(lob::sim::write_pcap_file(path.string(), capture.bytes) ==
          lob::sim::PcapEncodeError::None);
}

app::RuntimeConfig runtime_config(const std::filesystem::path &pcap,
                                  const std::filesystem::path &snapshot,
                                  const std::filesystem::path &journal) {
  app::RuntimeConfig config;
  config.mode = app::RuntimeConfig::Mode::REPLAY;
  config.adapter = app::RuntimeConfig::Adapter::NASDAQ_ITCH50;
  config.pcap_path = pcap.string();
  config.resume_state = false;
  config.session = "CYCLE00001";
  config.source_address = "10.0.0.1";
  config.source_port = 30'000;
  config.multicast_group = "239.1.1.1";
  config.multicast_port = 30'001;
  config.validate_checksums = true;
  config.journal_path = journal.string();
  config.snapshot_path = snapshot.string();
  config.persistence_backend =
      app::RuntimeConfig::PersistenceBackend::PORTABLE_V3_V2;
  config.persistence_sync = app::RuntimeConfig::PersistenceSync::NONE;
  config.snapshot_interval_events = 0;
  config.snapshot_retention_count = 2;
  config.order_capacity = 64;
  config.active_order_capacity = 64;
  config.participant_position_capacity = 16;
  config.match_capacity = 16;
  config.idle_sleep_ns = 1'000;
  config.stop_on_gap = true;
  config.write_snapshot_on_shutdown = true;
  config.watchdog_enabled = false;
#ifndef _WIN32
  config.metrics_port = static_cast<std::uint16_t>(
      20'000 + (static_cast<unsigned>(::getpid()) % 20'000));
#else
  config.metrics_port = 39'108;
#endif
  return config;
}

void test_runtime_restart_continues_portable_state() {
  constexpr std::string_view initial = R"(
session CYCLE00001
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=Q
packet sequence=2
R locate=7 tracking=2 timestamp=2 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
packet sequence=3
A locate=7 tracking=3 timestamp=3 order=42 side=B shares=100 stock=TEST price=1250000
end
)";
  constexpr std::string_view continuation = R"(
session CYCLE00001
packet sequence=4
X locate=7 tracking=4 timestamp=4 order=42 shares=10
end
)";

  const auto initial_pcap = path_for("initial.pcap");
  const auto continuation_pcap = path_for("continuation.pcap");
  const auto snapshot = path_for("state.snapshot");
  const auto journal = path_for("events.journal");
  remove_artifacts(snapshot, journal);
  write_capture(initial_pcap, initial);
  write_capture(continuation_pcap, continuation);

  auto config = runtime_config(initial_pcap, snapshot, journal);
  require(app::run_runtime(config) == 0);
  require(std::filesystem::exists(snapshot));
  require(std::filesystem::exists(journal));

  config.pcap_path = continuation_pcap.string();
  config.resume_state = true;
  require(app::run_runtime(config) == 0);

  core::PortablePersistenceConfig persisted;
  persisted.snapshot_path = snapshot.string();
  persisted.journal_path = journal.string();
  persisted.order_capacity = 64;
  persisted.state_limits.active_order_capacity = 64;
  persisted.state_limits.participant_position_capacity = 16;
  persisted.state_limits.match_capacity = 16;
  persisted.sync_mode = core::journal::JournalSyncMode::None;
  auto restored = core::PortableRuntimePersistence::start(persisted);
  require(static_cast<bool>(restored));
  require(restored.state->current_journal_sequence() == 3);
  require(restored.state->engine().get_order_shares(42) == 90);
  restored.state.reset();

  std::filesystem::remove(initial_pcap);
  std::filesystem::remove(continuation_pcap);
  remove_artifacts(snapshot, journal);
}

} // namespace

int main() {
  test_runtime_restart_continues_portable_state();
  return 0;
}
