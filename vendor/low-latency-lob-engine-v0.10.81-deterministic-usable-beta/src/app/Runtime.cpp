#include "app/Runtime.h"
#include "app/RuntimeConfig.h"
#include "app/StructuredLog.h"
#include "core/BookPublisher.h"
#include "core/BookSnapshot.h"
#include "core/IngestionPipeline.h"
#include "core/InterpretationExport.h"
#include "core/InterpretationPublicationBridge.h"
#include "core/Metrics.h"
#include "core/MmapEventReader.h"
#include "core/PortableRuntimePersistence.h"
#include "net/MulticastReceiver.h"
#include "net/RecoveryRetryScheduler.h"
#include "net/SequenceTracker.h"
#include "net/SoupTcpRecoveryClient.h"
#include "net/UnixInterpretationControlTransport.h"
#include "net/UnixInterpretationReplayTransport.h"
#include "net/UnixInterpretationTransport.h"
#include "protocol/StockDirectory.h"
#include "utils/ThreadUtils.h"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <poll.h>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace {

std::atomic_bool g_stop_requested{false};

void signal_handler(int) noexcept {
    g_stop_requested.store(true, std::memory_order_relaxed);
}

class MetricsHttpServer final {
  public:
    struct Response {
        int status;
        std::string content_type;
        std::string body;
    };
    using Renderer = std::function<Response(std::string_view)>;

    MetricsHttpServer(std::string bind, uint16_t port, Renderer renderer)
        : bind_(std::move(bind)), port_(port), renderer_(std::move(renderer)) {}

    ~MetricsHttpServer() { stop(); }

    bool start(std::string &error) {
        const int socket_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd == -1) {
            error = "metrics socket failed";
            return false;
        }
        fd_.store(socket_fd, std::memory_order_release);
        int reuse = 1;
        (void)::setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse,
                           sizeof(reuse));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port_);
        if (::inet_pton(AF_INET, bind_.c_str(), &address.sin_addr) != 1 ||
            ::bind(socket_fd, reinterpret_cast<const sockaddr *>(&address),
                   sizeof(address)) != 0 ||
            ::listen(socket_fd, 16) != 0) {
            error =
                "metrics bind/listen failed: " + std::string(std::strerror(errno));
            stop();
            return false;
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() noexcept {
        running_.store(false, std::memory_order_release);
        const int socket_fd = fd_.exchange(-1, std::memory_order_acq_rel);
        if (socket_fd != -1) {
            ::shutdown(socket_fd, SHUT_RDWR);
            ::close(socket_fd);
        }
        if (thread_.joinable())
            thread_.join();
    }

  private:
    void run() {
        running_.store(true, std::memory_order_release);
        while (running_.load(std::memory_order_relaxed)) {
            const int socket_fd = fd_.load(std::memory_order_acquire);
            if (socket_fd == -1)
                break;
            pollfd descriptor{socket_fd, POLLIN, 0};
            const int ready = ::poll(&descriptor, 1, 250);
            if (ready <= 0)
                continue;
            const int client = ::accept(socket_fd, nullptr, nullptr);
            if (client == -1)
                continue;
            char request[512]{};
            (void)::recv(client, request, sizeof(request) - 1, 0);
            const auto first_space = std::strchr(request, ' ');
            const auto second_space =
                first_space ? std::strchr(first_space + 1, ' ') : nullptr;
            const std::string_view path =
                first_space && second_space
                    ? std::string_view(
                          first_space + 1,
                          static_cast<std::size_t>(second_space - first_space - 1))
                    : std::string_view{};
            const Response rendered = renderer_(path);
            const char *reason = rendered.status == 200   ? "OK"
                                 : rendered.status == 503 ? "Service Unavailable"
                                                          : "Not Found";
            const std::string response =
                "HTTP/1.1 " + std::to_string(rendered.status) + " " + reason +
                "\r\nContent-Type: " + rendered.content_type +
                "\r\nContent-Length: " + std::to_string(rendered.body.size()) +
                "\r\nConnection: close\r\n\r\n" + rendered.body;
#ifdef MSG_NOSIGNAL
            constexpr int send_flags = MSG_NOSIGNAL;
#else
            constexpr int send_flags = 0;
#endif
            (void)::send(client, response.data(), response.size(), send_flags);
            ::close(client);
        }
    }

    std::string bind_;
    uint16_t port_;
    Renderer renderer_;
    std::atomic<int> fd_{-1};
    std::atomic_bool running_{false};
    std::thread thread_;
};

bool file_exists(const std::string &path) {
    std::error_code error;
    return std::filesystem::exists(path, error);
}

std::uint64_t monotonic_now_ns() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::vector<std::string> journal_files(const std::string &base) {
    std::vector<std::string> result;
    const std::filesystem::path base_path(base);
    const auto directory = base_path.parent_path().empty()
                               ? std::filesystem::path(".")
                               : base_path.parent_path();
    const std::string prefix = base_path.filename().string() + ".segment.";
    std::error_code error;
    for (const auto &entry :
         std::filesystem::directory_iterator(directory, error)) {
        if (entry.path().filename().string().rfind(prefix, 0) == 0)
            result.push_back(entry.path().string());
    }
    std::sort(result.begin(), result.end());
    if (file_exists(base))
        result.push_back(base);
    return result;
}

} // namespace

namespace app {

int run_runtime(const RuntimeConfig &config) {
    (void)ThreadUtils::pin_current_thread(config.engine_core_id);
    if (config.engine_realtime)
        (void)ThreadUtils::set_realtime_priority();

    core::Metrics metrics;
    auto publication_channel = std::make_unique<core::PublicationChannel>();
    std::atomic_bool ready{false};
    std::atomic_bool fatal{false};
    std::atomic_bool durability_lost{false};
    std::atomic_bool recovery_terminal{false};
    std::atomic<uint64_t> last_heartbeat_ns{0};
    const auto heartbeat = [&] {
        last_heartbeat_ns.store(monotonic_now_ns(), std::memory_order_release);
    };
    heartbeat();
    const bool portable_persistence =
        config.persistence_backend ==
        RuntimeConfig::PersistenceBackend::PORTABLE_V3_V2;
    std::unique_ptr<core::PortableRuntimeState> portable_state;
    std::unique_ptr<LobEngine> legacy_engine;
    std::unique_ptr<protocol::StockDirectory> legacy_stock_directory;
    uint64_t last_journal_sequence = 0;
    bool journal_has_events = false;
    if (portable_persistence) {
        core::PortablePersistenceConfig persistence_config;
        persistence_config.snapshot_path = config.snapshot_path;
        persistence_config.journal_path = config.journal_path;
        persistence_config.resume_state = config.resume_state;
        persistence_config.order_capacity = config.order_capacity;
        persistence_config.state_limits.active_order_capacity =
            config.active_order_capacity;
        persistence_config.state_limits.participant_position_capacity =
            config.participant_position_capacity;
        persistence_config.state_limits.match_capacity = config.match_capacity;
        switch (config.persistence_sync) {
        case RuntimeConfig::PersistenceSync::NONE:
            persistence_config.sync_mode = core::journal::JournalSyncMode::None;
            break;
        case RuntimeConfig::PersistenceSync::DATA:
            persistence_config.sync_mode = core::journal::JournalSyncMode::Data;
            break;
        case RuntimeConfig::PersistenceSync::FULL:
            persistence_config.sync_mode = core::journal::JournalSyncMode::Full;
            break;
        }
        auto startup = core::PortableRuntimePersistence::start(persistence_config);
        if (!startup) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR,
                "portable_persistence_startup_failed",
                "startup_status=" +
                    std::to_string(static_cast<unsigned>(startup.status)) +
                    " restart_status=" +
                    std::to_string(static_cast<unsigned>(startup.restart_status)) +
                    " committer_status=" +
                    std::to_string(static_cast<unsigned>(startup.committer_status)));
            return 3;
        }
        if (startup.state->restored_from_backup()) {
            app::StructuredLog::write(app::StructuredLog::Level::WARN,
                                      "snapshot_restored_from_backup",
                                      config.snapshot_path + ".bak.1");
        }
        if (startup.state->recovered_incomplete_tail()) {
            app::StructuredLog::write(app::StructuredLog::Level::WARN,
                                      "journal_incomplete_tail_recovered",
                                      config.journal_path);
        }
        portable_state = std::move(startup.state);
    } else {
        const auto existing_journals = journal_files(config.journal_path);
        if (config.mode == app::RuntimeConfig::Mode::REPLAY &&
            !config.resume_state &&
            (!existing_journals.empty() || file_exists(config.snapshot_path))) {
            std::cerr << "Replay refuses to overwrite existing state; choose new "
                         "paths or enable engine.resume_state\n";
            return 2;
        }
        const auto journals = journal_files(config.journal_path);
        if (config.resume_state && !journals.empty()) {
            for (const auto &journal : journals) {
                uint64_t segment_last = 0;
                bool segment_has_events = false;
                if (!core::journal_last_sequence(journal, segment_last,
                                                 segment_has_events)) {
                    app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                              "journal_validation_failed", journal);
                    return 2;
                }
                if (segment_has_events) {
                    last_journal_sequence = segment_last;
                    journal_has_events = true;
                }
            }
        }

        // Rebuild without publishing historical events. The live publication
        // channel is attached only after snapshot and journal replay complete.
        legacy_engine = std::make_unique<LobEngine>(
            config.order_capacity, config.active_order_capacity, nullptr,
            config.participant_position_capacity, config.match_capacity);
        legacy_stock_directory = std::make_unique<protocol::StockDirectory>();
        uint64_t snapshot_sequence = 0;
        bool restored_snapshot = false;
        if (config.resume_state && (file_exists(config.snapshot_path) ||
                                    file_exists(config.snapshot_path + ".bak.1"))) {
            if (!core::BookSnapshotFile::restore(config.snapshot_path, *legacy_engine,
                                                 snapshot_sequence)) {
                if (!core::BookSnapshotFile::restore(config.snapshot_path + ".bak.1",
                                                     *legacy_engine,
                                                     snapshot_sequence)) {
                    app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                              "snapshot_restore_failed",
                                              config.snapshot_path);
                    return 3;
                }
                app::StructuredLog::write(app::StructuredLog::Level::WARN,
                                          "snapshot_restored_from_backup",
                                          config.snapshot_path + ".bak.1");
            }
            restored_snapshot = true;
            if (journal_has_events && last_journal_sequence < snapshot_sequence) {
                std::cerr << "Journal ends before snapshot sequence; refusing "
                             "incoherent startup\n";
                return 3;
            }
        }

        if (config.resume_state && journal_has_events) {
            const uint64_t first_to_apply =
                restored_snapshot ? snapshot_sequence + 1 : 0;
            core::JournalReplayStats replay_stats{};
            for (const auto &journal : journals) {
                if (!core::JournalReplayer::replay(journal, *legacy_engine,
                                                   first_to_apply, &replay_stats)) {
                    app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                              "journal_replay_failed", journal);
                    return 4;
                }
            }
        }
    }

    LobEngine &engine =
        portable_persistence ? portable_state->engine() : *legacy_engine;
    protocol::StockDirectory &stock_directory = portable_persistence
                                                    ? portable_state->directory()
                                                    : *legacy_stock_directory;
    std::unique_ptr<core::InterpretationExportGate> interpretation_export;
    if (config.interpretation_export_enabled) {
        try {
            interpretation_export =
                std::make_unique<core::InterpretationExportGate>(
                    core::InterpretationExportGate::Config{
                        true,
                        config.interpretation_export_capacity,
                        config.interpretation_export_schema_version,
                        config.interpretation_publish_events ||
                            config.interpretation_publish_normalized_events,
                        config.interpretation_publish_snapshots,
                        config.interpretation_fail_closed_on_overflow,
                        config.interpretation_publish_quality_records,
                        config.interpretation_publish_control_records});
        } catch (const std::exception &exception) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR,
                "interpretation_export_startup_failed", exception.what());
            return 5;
        }
    }
    std::unique_ptr<net::UnixInterpretationPublisher> interpretation_publisher;
    std::unique_ptr<core::InterpretationPublicationBridge> interpretation_bridge;
    std::unique_ptr<net::UnixInterpretationControlServer> interpretation_control;
    std::unique_ptr<net::UnixInterpretationReplayServer> interpretation_replay;
    if (config.interpretation_export_enabled &&
        config.interpretation_export_transport == "unix_stream") {
        try {
            net::UnixInterpretationPublisher::Config transport_config;
            transport_config.path = config.interpretation_export_socket_path;
            transport_config.maximum_pending_bytes =
                config.interpretation_export_max_pending_bytes;
            interpretation_publisher =
                std::make_unique<net::UnixInterpretationPublisher>(
                    std::move(transport_config));
            if (!interpretation_publisher->open()) {
                app::StructuredLog::write(
                    app::StructuredLog::Level::ERROR,
                    "interpretation_transport_startup_failed",
                    interpretation_publisher->last_error());
                return 5;
            }
            interpretation_bridge =
                std::make_unique<core::InterpretationPublicationBridge>(
                    *interpretation_export, *interpretation_publisher,
                    core::InterpretationPublicationBridge::ReplayConfig{
                        config.interpretation_replay_max_events,
                        config.interpretation_replay_max_bytes});
        } catch (const std::exception &exception) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR,
                "interpretation_transport_startup_failed", exception.what());
            return 5;
        }
    }
    if (config.interpretation_control_enabled) {
        try {
            net::UnixInterpretationControlServer::Config control_config;
            control_config.path = config.interpretation_control_socket_path;
            control_config.maximum_pending_bytes =
                config.interpretation_control_max_pending_bytes;
            interpretation_control =
                std::make_unique<net::UnixInterpretationControlServer>(
                    std::move(control_config));
            if (!interpretation_control->open()) {
                app::StructuredLog::write(
                    app::StructuredLog::Level::ERROR,
                    "interpretation_control_startup_failed",
                    interpretation_control->last_error());
                return 5;
            }
        } catch (const std::exception &exception) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR,
                "interpretation_control_startup_failed", exception.what());
            return 5;
        }
    }
    if (config.interpretation_replay_enabled) {
        try {
            net::UnixInterpretationReplayServer::Config replay_config;
            replay_config.path = config.interpretation_replay_socket_path;
            replay_config.maximum_pending_bytes =
                config.interpretation_replay_max_pending_bytes;
            interpretation_replay =
                std::make_unique<net::UnixInterpretationReplayServer>(
                    std::move(replay_config));
            if (!interpretation_replay->open()) {
                app::StructuredLog::write(
                    app::StructuredLog::Level::ERROR,
                    "interpretation_replay_startup_failed",
                    interpretation_replay->last_error());
                return 5;
            }
        } catch (const std::exception& exception) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR,
                "interpretation_replay_startup_failed", exception.what());
            return 5;
        }
    }
    engine.set_publication_channel(publication_channel.get());
    core::BookPublisher::Config publisher_config;
    publisher_config.multicast_group = config.multicast_group;
    publisher_config.multicast_port = config.multicast_port;
    publisher_config.archive_enabled = !portable_persistence;
    publisher_config.mmap_filepath = config.journal_path;
    publisher_config.mmap_initial_capacity_bytes =
        config.mmap_initial_capacity_bytes;
    publisher_config.journal_rotate_bytes = config.journal_rotate_bytes;
    publisher_config.journal_retention_segments =
        config.journal_retention_segments;
    publisher_config.archive_batch_size = config.archive_batch_size;
    publisher_config.initial_sequence =
        journal_has_events ? last_journal_sequence + 1 : 0;
    publisher_config.archiver_core_id = config.archiver_core_id;
    publisher_config.multicast_core_id = config.multicast_core_id;
    publisher_config.idle_sleep_ns = config.idle_sleep_ns;
    publisher_config.metrics = &metrics;
    core::BookPublisher publisher(*publication_channel, publisher_config);
    std::unique_ptr<net::IGapRecoveryClient> recovery;
    if (config.mode == app::RuntimeConfig::Mode::LIVE &&
        !config.recovery_host.empty()) {
        recovery = std::make_unique<net::SoupTcpRecoveryClient>(
            net::SoupTcpRecoveryClient::Config{
                config.recovery_host, config.recovery_port,
                config.recovery_username, config.recovery_password,
                config.recovery_connect_timeout_ms,
                config.recovery_read_timeout_ms});
    } else {
        recovery = std::make_unique<net::NullGapRecoveryClient>();
    }
    std::unique_ptr<net::RecoveryRetryScheduler> retry_scheduler;
    if (config.mode == app::RuntimeConfig::Mode::LIVE &&
        config.recovery_buffer_enabled) {
        constexpr std::uint64_t ns_per_ms = 1'000'000;
        retry_scheduler = std::make_unique<net::RecoveryRetryScheduler>(
            net::RecoveryRetryScheduler::Config{
                8, config.recovery_retry_limit,
                static_cast<std::uint64_t>(config.recovery_initial_backoff_ms) *
                    ns_per_ms,
                static_cast<std::uint64_t>(config.recovery_max_backoff_ms) *
                    ns_per_ms,
                static_cast<std::uint64_t>(config.recovery_max_elapsed_ms) *
                    ns_per_ms});
    }
    const auto update_recovery_metrics = [&] {
        if (!retry_scheduler)
            return;
        const auto &recovery_stats = retry_scheduler->stats();
        metrics.set_recovery(
            retry_scheduler->pending_sessions(), recovery_stats.retry_attempts,
            recovery_stats.recovered_sessions, recovery_stats.budget_exhaustions,
            recovery_stats.terminal_failures);
    };
    IngestionPipeline::ProfilingConfig pipeline_config;
    IngestionPipeline *active_pipeline_for_snapshot = nullptr;
    std::uint64_t last_control_acknowledged_sequence = 0;
    const net::UnixInterpretationControlServer::Handler control_handler =
        [&](const core::interpretation::InterpretationControlRequest &request)
        -> std::optional<core::interpretation::InterpretationControlResponse> {
        if (!interpretation_export || !interpretation_bridge) return std::nullopt;
        const auto export_status = interpretation_export->status();
        core::interpretation::InterpretationControlResponse response{};
        response.request_id = request.request_id;
        response.server_kinetic_sequence = export_status.last_kinetic_sequence;
        response.acknowledged_kinetic_sequence =
            last_control_acknowledged_sequence;
        switch (request.kind) {
        case core::interpretation::ControlRequestKind::Ping:
            response.status = core::interpretation::ControlResponseStatus::Ok;
            response.resync_required = export_status.resync_required ||
                                       interpretation_bridge->snapshot_required();
            return response;
        case core::interpretation::ControlRequestKind::RequestResynchronization:
            interpretation_bridge->request_resynchronization();
            response.status =
                core::interpretation::ControlResponseStatus::ResyncRequired;
            response.resync_required = true;
            return response;
        case core::interpretation::ControlRequestKind::Acknowledge:
            if (request.last_kinetic_sequence > export_status.last_kinetic_sequence) {
                response.status = core::interpretation::ControlResponseStatus::Rejected;
                response.resync_required = true;
                return response;
            }
            last_control_acknowledged_sequence =
                std::max(last_control_acknowledged_sequence,
                         request.last_kinetic_sequence);
            response.status = core::interpretation::ControlResponseStatus::Ok;
            response.resync_required = export_status.resync_required ||
                                       interpretation_bridge->snapshot_required();
            response.acknowledged_kinetic_sequence =
                last_control_acknowledged_sequence;
            return response;
        case core::interpretation::ControlRequestKind::RequestReplay:
            response.status =
                core::interpretation::ControlResponseStatus::Unsupported;
            return response;
        }
        response.status = core::interpretation::ControlResponseStatus::Unsupported;
        return response;
    };
    const auto service_interpretation = [&] {
        if (interpretation_control &&
            !interpretation_control->service(control_handler)) {
            app::StructuredLog::write(
                app::StructuredLog::Level::WARN,
                "interpretation_control_service_failed",
                interpretation_control->last_error());
        }
        if (interpretation_control) {
            const auto &control_stats = interpretation_control->stats();
            metrics.set_interpretation_control(
                control_stats.requests_received,
                control_stats.responses_queued,
                control_stats.responses_sent,
                control_stats.clients_accepted,
                control_stats.clients_closed,
                control_stats.malformed_requests,
                control_stats.handler_failures,
                control_stats.backpressure_disconnects,
                interpretation_control->client_connected());
        }
        if (!interpretation_bridge) return;
        if (!interpretation_bridge->service()) {
            app::StructuredLog::write(
                app::StructuredLog::Level::WARN,
                "interpretation_transport_service_failed",
                interpretation_publisher->last_error());
        }
        if (interpretation_bridge->snapshot_required() &&
            interpretation_bridge->client_connected() &&
            active_pipeline_for_snapshot != nullptr) {
            if (!interpretation_bridge->publish_snapshot(
                    active_pipeline_for_snapshot->active_engine(),
                    active_pipeline_for_snapshot->stock_directory())) {
                app::StructuredLog::write(
                    app::StructuredLog::Level::WARN,
                    "interpretation_snapshot_publication_failed",
                    "client remains behind snapshot barrier");
            }
        }
        (void)interpretation_bridge->pump_events();
        if (interpretation_replay) {
            const net::UnixInterpretationReplayServer::Provider provider =
                [&](std::uint64_t last_sequence)
                -> core::interpretation::ReplayHistoryRangeResult {
                return interpretation_bridge->replay_history().range_after(
                    last_sequence);
            };
            if (!interpretation_replay->service(provider)) {
                app::StructuredLog::write(
                    app::StructuredLog::Level::WARN,
                    "interpretation_replay_service_failed",
                    interpretation_replay->last_error());
            }
            const auto &replay_stats = interpretation_replay->stats();
            metrics.set_interpretation_replay(
                replay_stats.requests_received, replay_stats.batches_served,
                replay_stats.frames_queued, replay_stats.frames_sent,
                replay_stats.responses_queued, replay_stats.responses_sent,
                replay_stats.unavailable_requests, replay_stats.malformed_requests,
                replay_stats.clients_accepted, replay_stats.clients_closed,
                replay_stats.backpressure_disconnects,
                interpretation_replay->client_connected());
        }
        const auto &bridge_stats = interpretation_bridge->stats();
        const auto &transport_stats = interpretation_publisher->stats();
        metrics.set_interpretation_transport(
            bridge_stats.events_published,
            bridge_stats.snapshots_published,
            bridge_stats.event_transport_failures +
                bridge_stats.snapshot_failures,
            transport_stats.no_client_drops +
                bridge_stats.events_discarded_without_client,
            transport_stats.backpressure_disconnects,
            interpretation_bridge->client_connected(),
            interpretation_bridge->snapshot_required());
    };
    pipeline_config.gap_policy =
        config.stop_on_gap ? IngestionPipeline::GapPolicy::STOP_ON_GAP
                           : IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID;
    pipeline_config.print_final_report = false;
    pipeline_config.report_stream = nullptr;
    pipeline_config.metrics = &metrics;
    pipeline_config.normalized_event_committer =
        portable_persistence ? &portable_state->committer() : nullptr;
    pipeline_config.interpretation_export_gate = interpretation_export.get();
    pipeline_config.adapter =
        config.adapter == app::RuntimeConfig::Adapter::NASDAQ_ITCH50
            ? IngestionPipeline::AdapterKind::NASDAQ_ITCH50
            : IngestionPipeline::AdapterKind::LEGACY_SYNTHETIC;
    pipeline_config.expected_session = config.session;
    pipeline_config.feed_id = lob::domain::FeedId{config.feed_id};
    pipeline_config.channel_id = lob::domain::ChannelId{config.channel_id};
    pipeline_config.trading_day = lob::domain::TradingDay{config.trading_day};
    pipeline_config.enforce_session_identity = true;
    pipeline_config.expected_source_ipv4 = config.source_address;
    pipeline_config.expected_source_port = config.source_port;
    pipeline_config.expected_destination_ipv4 = config.multicast_group;
    pipeline_config.expected_destination_port = config.multicast_port;
    pipeline_config.validate_network_checksums = config.validate_checksums;
    pipeline_config.buffer_during_recovery = config.recovery_buffer_enabled;
    pipeline_config.live_buffer_limits = {config.recovery_buffer_max_messages,
                                          config.recovery_buffer_max_bytes};
    constexpr std::size_t session_width = 10;
    if (!pipeline_config.expected_session.empty() &&
        pipeline_config.expected_session.size() < session_width) {
        pipeline_config.expected_session.append(
            session_width - pipeline_config.expected_session.size(), ' ');
    }
    if (pipeline_config.expected_session.size() > session_width) {
        pipeline_config.expected_session.resize(session_width);
    }
    pipeline_config.on_recovery_pending = [&](std::string_view session) {
        if (!retry_scheduler)
            return;
        ready.store(false, std::memory_order_release);
        const auto observed =
            retry_scheduler->observe_pending(session, monotonic_now_ns());
        update_recovery_metrics();
        if (observed == net::RecoveryRetryScheduler::ObserveResult::Scheduled) {
            app::StructuredLog::write(app::StructuredLog::Level::WARN,
                                      "recovery_scheduled", session);
            return;
        }
        if (observed ==
            net::RecoveryRetryScheduler::ObserveResult::AlreadyScheduled) {
            return;
        }
        app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                  "recovery_schedule_failed", session);
        recovery_terminal.store(true, std::memory_order_release);
        fatal.store(true, std::memory_order_release);
        g_stop_requested.store(true, std::memory_order_release);
    };
    uint64_t next_snapshot_event = config.snapshot_interval_events;
    pipeline_config.on_packet = [&] {
        if (portable_persistence && active_pipeline_for_snapshot != nullptr &&
            active_pipeline_for_snapshot->stats().persistence_failures != 0) {
            app::StructuredLog::write(
                app::StructuredLog::Level::ERROR, "normalized_event_commit_failed",
                "portable journal commit failed; ingestion is quarantined");
            durability_lost.store(true, std::memory_order_release);
            ready.store(false, std::memory_order_release);
            fatal.store(true, std::memory_order_release);
            g_stop_requested.store(true, std::memory_order_release);
            return;
        }
        if (config.snapshot_interval_events != 0 && next_snapshot_event != 0) {
            const auto current = portable_persistence
                                     ? portable_state->committer().committed_events()
                                     : publisher.stats().events_archived;
            if (current >= next_snapshot_event && !durability_lost.load()) {
                if (!portable_persistence &&
                    !publisher.wait_until_idle(std::chrono::milliseconds(5000))) {
                    app::StructuredLog::write(
                        app::StructuredLog::Level::WARN,
                        "snapshot_checkpoint_deferred",
                        "publisher did not become idle");
                } else {
                    const LobEngine &checkpoint_engine =
                        active_pipeline_for_snapshot == nullptr
                            ? engine
                            : active_pipeline_for_snapshot->active_engine();
                    const protocol::StockDirectory &checkpoint_directory =
                        active_pipeline_for_snapshot == nullptr
                            ? stock_directory
                            : active_pipeline_for_snapshot->stock_directory();
                    const bool checkpoint_written =
                        portable_persistence
                            ? portable_state->checkpoint(
                                  checkpoint_engine, checkpoint_directory,
                                  config.snapshot_retention_count)
                            : core::BookSnapshotFile::write(
                                  config.snapshot_path, checkpoint_engine,
                                  publisher_config.initial_sequence + current - 1,
                                  config.snapshot_retention_count);
                    if (!checkpoint_written) {
                        app::StructuredLog::write(
                            app::StructuredLog::Level::ERROR,
                            "snapshot_write_failed", config.snapshot_path);
                        durability_lost.store(true);
                        ready.store(false);
                        fatal.store(true);
                    } else {
                        app::StructuredLog::write(
                            app::StructuredLog::Level::INFO,
                            "snapshot_checkpoint", config.snapshot_path);
                        next_snapshot_event =
                            current + config.snapshot_interval_events;
                    }
                }
            }
        }
        service_interpretation();
    };
    IngestionPipeline pipeline(*recovery, engine, stock_directory,
                               pipeline_config);
    active_pipeline_for_snapshot = &pipeline;
    const auto run_recovery_control = [&] {
        service_interpretation();
        if (!retry_scheduler || !retry_scheduler->has_pending())
            return;
        const auto tick = retry_scheduler->tick(
            monotonic_now_ns(), [&](std::string_view session) {
                return pipeline.retry_session(session);
            });
        update_recovery_metrics();
        if (tick.recovered != 0) {
            app::StructuredLog::write(app::StructuredLog::Level::INFO,
                                      "recovery_completed",
                                      pipeline_config.expected_session);
        }
        if (tick.failed()) {
            app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                      tick.budgets_exhausted != 0
                                          ? "recovery_budget_exhausted"
                                          : "recovery_terminal_failure",
                                      pipeline_config.expected_session);
            recovery_terminal.store(true, std::memory_order_release);
            fatal.store(true, std::memory_order_release);
            ready.store(false, std::memory_order_release);
            g_stop_requested.store(true, std::memory_order_release);
        } else if (!retry_scheduler->has_pending() &&
                   pipeline.all_sessions_authoritative() &&
                   !durability_lost.load(std::memory_order_acquire)) {
            ready.store(true, std::memory_order_release);
        }
        service_interpretation();
    };

    MetricsHttpServer metrics_server(
        config.metrics_bind, config.metrics_port, [&](std::string_view path) {
            (void)publisher.stats();
            std::ostringstream output;
            metrics.render_prometheus(output);
            if (path == "/metrics")
                return MetricsHttpServer::Response{200, "text/plain; version=0.0.4",
                                                   output.str()};
            if (path == "/healthz")
                return MetricsHttpServer::Response{
                    fatal.load() ? 503 : 200, "text/plain",
                    fatal.load() ? "unhealthy\n" : "ok\n"};
            if (path == "/readyz")
                return MetricsHttpServer::Response{
                    ready.load() && !durability_lost.load() ? 200 : 503, "text/plain",
                    ready.load() && !durability_lost.load() ? "ready\n"
                                                            : "not ready\n"};
            return MetricsHttpServer::Response{404, "text/plain", "not found\n"};
        });
    std::string error;
    if (!metrics_server.start(error)) {
        app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                  "metrics_server_failed", error);
        return 5;
    }
    publisher.start();
    ready.store(config.mode == app::RuntimeConfig::Mode::REPLAY,
                std::memory_order_release);
    app::StructuredLog::write(
        app::StructuredLog::Level::INFO, "runtime_started",
        config.mode == app::RuntimeConfig::Mode::LIVE ? "live" : "replay");

    int result = 0;
    if (config.mode == app::RuntimeConfig::Mode::REPLAY) {
        try {
            (void)pipeline.process_file(config.pcap_path);
            service_interpretation();
        } catch (const std::exception &exception) {
            app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                      "pcap_replay_failed", exception.what());
            fatal.store(true, std::memory_order_release);
            result = 6;
        }
        publisher.drain_and_stop();
    } else {
        const std::uint32_t control_poll_ms =
            config.recovery_buffer_enabled
                ? std::min<std::uint32_t>(250, config.recovery_initial_backoff_ms)
                : 250;
        net::MulticastReceiver receiver(
            {config.multicast_group, config.multicast_port,
             config.network_interface, config.receive_buffer_bytes,
             config.source_address, config.source_port, control_poll_ms});
        if (!receiver.open()) {
            app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                      "multicast_open_failed", receiver.last_error());
            fatal.store(true, std::memory_order_release);
            result = 7;
        } else {
            ready.store(true, std::memory_order_release);
            std::atomic_bool watchdog_stop{false};
            std::thread watchdog;
            if (config.watchdog_enabled) {
                watchdog = std::thread([&] {
                    while (!watchdog_stop.load(std::memory_order_relaxed) &&
                           !g_stop_requested.load()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        const auto now = monotonic_now_ns();
                        if (now > last_heartbeat_ns.load(std::memory_order_acquire) &&
                            now - last_heartbeat_ns.load(std::memory_order_acquire) >
                                static_cast<uint64_t>(config.watchdog_timeout_ms) *
                                    1'000'000ULL) {
                            app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                                      "watchdog_timeout",
                                                      "multicast receiver heartbeat stalled");
                            fatal.store(true);
                            ready.store(false);
                            g_stop_requested.store(true);
                            break;
                        }
                    }
                });
            }
            receiver.run(
                g_stop_requested,
                [&](const uint8_t *payload, uint32_t length) {
                    (void)pipeline.process_mold_packet(payload, length);
                    if (pipeline.replacement_pending()) {
                        app::StructuredLog::write(
                            app::StructuredLog::Level::ERROR, "session_identity_changed",
                            "trusted rebuild runner is not enabled until complete state "
                            "checkpoints are available");
                        fatal.store(true, std::memory_order_release);
                        ready.store(false, std::memory_order_release);
                        g_stop_requested.store(true, std::memory_order_release);
                        return;
                    }
                    if (config.stop_on_gap &&
                        pipeline.stats().messages_skipped_after_gap != 0) {
                        app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                                  "gap_unrecoverable",
                                                  "stopping live ingestion");
                        fatal.store(true);
                        ready.store(false);
                        g_stop_requested.store(true, std::memory_order_release);
                    }
                },
                heartbeat, run_recovery_control);
            watchdog_stop.store(true);
            if (watchdog.joinable())
                watchdog.join();
        }
        publisher.drain_and_stop();
        if (pipeline.stats().messages_skipped_after_gap != 0)
            result = 8;
        if (recovery_terminal.load(std::memory_order_acquire))
            result = 12;
    }

    const auto publication_stats = publisher.stats();
    if (publication_stats.publication_stream_compromised ||
        publication_stats.journal_write_failures != 0 ||
        pipeline.stats().persistence_failures != 0) {
        durability_lost.store(true);
        ready.store(false);
        fatal.store(true);
        result = 9;
        app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                  "durability_lost",
                                  "persistence failure or publication overflow");
    }
    if (pipeline.active_engine().validity() ==
        lob::domain::StateValidity::Quarantined) {
        ready.store(false);
        fatal.store(true);
        result = 11;
        app::StructuredLog::write(
            app::StructuredLog::Level::ERROR, "session_quarantined",
            "decode or state transition violated reconstruction invariants");
    }
    if (result == 0 && config.write_snapshot_on_shutdown) {
        bool snapshot_written = true;
        if (portable_persistence) {
            if (portable_state->current_journal_sequence()) {
                snapshot_written = portable_state->checkpoint(
                    pipeline.active_engine(), pipeline.stock_directory(),
                    config.snapshot_retention_count);
            }
        } else {
            const uint64_t sequence = publication_stats.events_archived == 0
                                          ? 0
                                          : publisher_config.initial_sequence +
                                                publication_stats.events_archived - 1;
            snapshot_written = core::BookSnapshotFile::write(
                config.snapshot_path, pipeline.active_engine(), sequence,
                config.snapshot_retention_count);
        }
        if (!snapshot_written) {
            app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                      "snapshot_write_failed", config.snapshot_path);
            result = 10;
        }
    }
    metrics_server.stop();
    return result;
}

} // namespace app

namespace app {

int run_compatibility_application(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "Usage: lob-engine <config.conf> [live|replay]\n";
        return 64;
    }
    app::RuntimeConfig config;
    std::string error;
    if (!app::load_runtime_config(argv[1], config, error)) {
        app::StructuredLog::write(app::StructuredLog::Level::ERROR,
                                  "configuration_invalid", error);
        return 64;
    }
    const std::string requested_mode = argv[2];
    if (requested_mode != "live" && requested_mode != "replay") {
        app::StructuredLog::write(app::StructuredLog::Level::ERROR, "invalid_mode",
                                  requested_mode);
        return 64;
    }
    if ((requested_mode == "live" &&
         config.mode != app::RuntimeConfig::Mode::LIVE) ||
        (requested_mode == "replay" &&
         config.mode != app::RuntimeConfig::Mode::REPLAY)) {
        std::cerr
            << "Command-line mode does not match engine.mode in configuration\n";
        return 64;
    }
    g_stop_requested.store(false, std::memory_order_release);
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    return run_runtime(config);
}

int run_role_application(int argc, char **argv,
                         RuntimeConfig::Mode required_mode,
                         std::string_view program_name) {
    if (argc != 2) {
        std::cerr << "Usage: " << program_name << " <config.conf>\n";
        return 64;
    }

    RuntimeConfig config;
    std::string error;
    if (!load_runtime_config(argv[1], config, error)) {
        StructuredLog::write(StructuredLog::Level::ERROR, "configuration_invalid",
                             error);
        return 64;
    }
    if (config.mode != required_mode) {
        const std::string expected =
            required_mode == RuntimeConfig::Mode::LIVE ? "live" : "replay";
        std::cerr << program_name << " requires engine.mode = " << expected
                  << " in configuration\n";
        return 64;
    }

    g_stop_requested.store(false, std::memory_order_release);
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    return run_runtime(config);
}

} // namespace app
