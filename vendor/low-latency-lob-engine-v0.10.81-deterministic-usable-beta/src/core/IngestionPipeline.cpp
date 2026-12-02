#include "core/IngestionPipeline.h"
#include "io/PcapReader.h"
#include "net/EthernetIpUdp.h"
#include "net/MoldUdp64.h"
#include "adapters/legacy/LegacySyntheticItchAdapter.h"
#include "adapters/nasdaq/NasdaqItch50Adapter.h"
#include "utils/Endian.h"
#include "core/MethodTrace.h"

#include <charconv>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace {

std::optional<std::array<std::uint8_t, 4>> parse_ipv4(std::string_view text) {
    std::array<std::uint8_t, 4> address{};
    for (std::size_t index = 0; index < address.size(); ++index) {
        const auto separator = text.find('.');
        const std::string_view component = separator == std::string_view::npos
            ? text : text.substr(0, separator);
        unsigned value = 0;
        const auto result = std::from_chars(
            component.data(), component.data() + component.size(), value);
        if (component.empty() || result.ec != std::errc{} ||
            result.ptr != component.data() + component.size() || value > 255) {
            return std::nullopt;
        }
        address[index] = static_cast<std::uint8_t>(value);
        if (index + 1 == address.size()) {
            if (separator != std::string_view::npos) return std::nullopt;
        } else {
            if (separator == std::string_view::npos) return std::nullopt;
            text.remove_prefix(separator + 1);
        }
    }
    return address;
}

bool address_matches(
    const std::array<std::uint8_t, 16>& observed,
    const std::optional<std::array<std::uint8_t, 4>>& expected) {
    if (!expected) return true;
    for (std::size_t index = 0; index < expected->size(); ++index) {
        if (observed[index] != (*expected)[index]) return false;
    }
    return true;
}

}  // namespace

IngestionPipeline::IngestionPipeline(net::IGapRecoveryClient& recovery_client,
                                     LobEngine& engine,
                                     protocol::StockDirectory& directory)
    : IngestionPipeline(recovery_client, engine, directory, ProfilingConfig{}) {}

IngestionPipeline::IngestionPipeline(net::IGapRecoveryClient& recovery_client,
                                     LobEngine& engine,
                                     protocol::StockDirectory& directory,
                                     ProfilingConfig profiling)
    : engine_(&engine), directory_(&directory),
      legacy_decoder_(directory), nasdaq_decoder_(directory),
      sequence_tracker_(
          recovery_client, profiling.max_sessions, {},
          profiling.gap_policy == GapPolicy::STOP_ON_GAP
              ? net::RecoveryFailureMode::Quarantine
              : net::RecoveryFailureMode::ContinueCompromised,
          profiling.live_buffer_limits),
      session_guard_(
          profiling.enforce_session_identity
              ? std::string_view{profiling.expected_session}
              : std::string_view{}),
      profiling_(profiling) {
    if (!profiling_.expected_source_ipv4.empty()) {
        expected_source_ipv4_ = parse_ipv4(profiling_.expected_source_ipv4);
        if (!expected_source_ipv4_) {
            throw std::invalid_argument("invalid expected source IPv4 address");
        }
    }
    if (!profiling_.expected_destination_ipv4.empty()) {
        expected_destination_ipv4_ = parse_ipv4(
            profiling_.expected_destination_ipv4);
        if (!expected_destination_ipv4_) {
            throw std::invalid_argument("invalid expected destination IPv4 address");
        }
    }
    core::latency_profiler().set_enabled(profiling_.enabled);
}

bool IngestionPipeline::decode_and_apply(
    std::string_view session, std::uint64_t sequence,
    const std::uint8_t* data, std::uint16_t length,
    std::optional<lob::domain::CaptureTimestamp> capture_timestamp,
    bool recovered) {
    const auto session_id = lob::domain::SessionId::from_text(session);
    if (!session_id) {
        ++stats_.mold_packets_malformed;
        return false;
    }
    const lob::domain::SourceContext context{
        {profiling_.feed_id, profiling_.channel_id, *session_id,
         profiling_.trading_day},
        lob::domain::FeedSequence{sequence},
        lob::domain::ExchangeTimestamp{0}, capture_timestamp, std::nullopt};
    auto outcome = profiling_.adapter == AdapterKind::NASDAQ_ITCH50
        ? nasdaq_decoder_.decode_message(data, length, context)
        : legacy_decoder_.decode_message(data, length, context);
    if (const auto* event =
            std::get_if<lob::domain::NormalizedEvent>(&outcome)) {
        std::optional<LobEngine::OrderView> previous_order;
        if (profiling_.interpretation_export_gate != nullptr) {
            std::visit([&](const auto& payload) noexcept {
                using Payload = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<Payload,
                                             lob::domain::ExecuteOrderEvent> ||
                              std::is_same_v<Payload,
                                             lob::domain::CancelOrderEvent> ||
                              std::is_same_v<Payload,
                                             lob::domain::DeleteOrderEvent>) {
                    previous_order = engine_->order_view(payload.order_id.value());
                } else if constexpr (std::is_same_v<Payload,
                                                     lob::domain::ReplaceOrderEvent>) {
                    previous_order = engine_->order_view(
                        payload.original_order_id.value());
                }
            }, event->payload);
        }
        const auto result = profiling_.normalized_event_committer == nullptr
            ? engine_->apply(*event)
            : engine_->apply_with_commit(
                  *event, *profiling_.normalized_event_committer);
        const bool accepted =
            result.status() == lob::domain::TransitionStatus::Applied ||
            result.status() == lob::domain::TransitionStatus::Ignored;
        if (accepted) {
            ++stats_.itch_messages_decoded;
            if (profiling_.normalized_event_committer != nullptr) {
                ++stats_.normalized_events_committed;
            }
        } else {
            ++stats_.transitions_rejected;
            if (result.error() == lob::domain::ErrorCode::PersistenceFailure) {
                ++stats_.persistence_failures;
            }
            if (result.status() ==
                    lob::domain::TransitionStatus::Quarantined ||
                result.status() ==
                    lob::domain::TransitionStatus::CapacityExhausted) {
                ++stats_.quarantine_events;
                state_blocked_ = true;
                if (profiling_.interpretation_export_gate != nullptr)
                    profiling_.interpretation_export_gate->note_quarantined();
            }
        }
        if (profiling_.interpretation_export_gate != nullptr) {
            const bool durable_commit_succeeded =
                profiling_.normalized_event_committer != nullptr &&
                (result.status() == lob::domain::TransitionStatus::Applied ||
                 (result.status() == lob::domain::TransitionStatus::Ignored &&
                  event->kind() == lob::domain::EventKind::AdapterExtension));
            const auto journal_sequence =
                durable_commit_succeeded
                    ? profiling_.normalized_event_committer->last_journal_sequence()
                    : std::nullopt;
            (void)profiling_.interpretation_export_gate->publish_transition(
                *event, result, durable_commit_succeeded, journal_sequence,
                previous_order, recovered);
        }
        return result.status() == lob::domain::TransitionStatus::Applied ||
               result.status() == lob::domain::TransitionStatus::Ignored;
    }

    const auto& failure = std::get<lob::domain::ProcessingError>(outcome);
    const auto result = engine_->handle_error(failure);
    if (failure.code == lob::domain::ErrorCode::UnsupportedMessageType) {
        ++stats_.itch_messages_unsupported;
    } else if (failure.classification ==
               lob::domain::ErrorClass::ExpectedCondition) {
        ++stats_.itch_messages_decoded;
    } else {
        ++stats_.itch_messages_malformed;
    }
    if (result.status() == lob::domain::TransitionStatus::Quarantined) {
        ++stats_.quarantine_events;
        state_blocked_ = true;
        if (profiling_.interpretation_export_gate != nullptr)
            profiling_.interpretation_export_gate->note_quarantined();
    }
    if (profiling_.interpretation_export_gate != nullptr) {
        (void)profiling_.interpretation_export_gate->publish_processing_error(
            failure, result);
    }
    return result.status() == lob::domain::TransitionStatus::Ignored;
}

void IngestionPipeline::refresh_sequence_stats() noexcept {
    stats_.sequence = sequence_tracker_.aggregate_stats();
    stats_.sessions_seen = sequence_tracker_.sessions_observed();
    stats_.messages_buffered_during_recovery =
        stats_.sequence.live_messages_buffered;
    stats_.buffered_messages_drained =
        stats_.sequence.buffered_messages_drained;
    stats_.recovery_buffer_failures =
        stats_.sequence.buffer_capacity_failures;
    const auto& identity_stats = session_guard_.stats();
    stats_.session_replacements_detected =
        identity_stats.replacements_detected;
    stats_.session_replacement_packets_rejected =
        identity_stats.replacement_packets_blocked;
    stats_.session_replacements_after_clean_close =
        identity_stats.replacements_after_clean_close;
    if (profiling_.interpretation_export_gate != nullptr) {
        const auto export_status =
            profiling_.interpretation_export_gate->status();
        stats_.interpretation_events_exported = export_status.events_exported;
        stats_.interpretation_export_overflows = export_status.overflow_count;
        stats_.interpretation_resync_requests = export_status.resync_requests;
        stats_.interpretation_export_compromised = export_status.compromised;
        stats_.interpretation_resync_required = export_status.resync_required;
        if (profiling_.metrics != nullptr) {
            profiling_.metrics->set_interpretation_export(
                stats_.interpretation_events_exported,
                stats_.interpretation_export_overflows,
                stats_.interpretation_resync_requests,
                stats_.interpretation_export_compromised,
                stats_.interpretation_resync_required,
                export_status.last_feed_sequence,
                export_status.last_journal_sequence,
                export_status.occupancy,
                export_status.last_consumer_latency_ns,
                export_status.snapshot_feed_sequence);
        }
    }
}

core::ChannelRebuildCoordinator::CommitResult
IngestionPipeline::commit_rebuilt_state(
    core::ChannelRebuildCoordinator& coordinator,
    LobEngine& rebuilt_engine,
    protocol::StockDirectory& rebuilt_directory) {
    const auto result = coordinator.commit(
        session_guard_,
        [&](const core::ChannelRebuildCoordinator::CommitTicket& ticket) {
            if (&rebuilt_engine == engine_ || &rebuilt_directory == directory_ ||
                rebuilt_engine.validity() !=
                    lob::domain::StateValidity::Valid ||
                !rebuilt_engine.check_consistency().valid()) {
                return false;
            }
            const auto digest = rebuilt_engine.state_digest();
            if (!digest || *digest != ticket.digest ||
                rebuilt_directory.known_instrument_count() !=
                    rebuilt_engine.instrument_count()) {
                return false;
            }

            bool directory_consistent = true;
            rebuilt_directory.for_each_known(
                [&](std::uint32_t, const protocol::InstrumentInfo& instrument) {
                    if (instrument.internal_instrument_id >
                        std::numeric_limits<std::uint16_t>::max()) {
                        directory_consistent = false;
                        return;
                    }
                    const auto symbol = rebuilt_engine.instrument_symbol(
                        static_cast<std::uint16_t>(
                            instrument.internal_instrument_id));
                    if (!symbol || *symbol != std::string_view{
                            instrument.ticker, sizeof(instrument.ticker)}) {
                        directory_consistent = false;
                    }
                });
            if (!directory_consistent ||
                !sequence_tracker_.reset_after_rebuild(
                    ticket.replacement_session, ticket.next_sequence)) {
                return false;
            }

            engine_ = &rebuilt_engine;
            directory_ = &rebuilt_directory;
            legacy_decoder_.rebind_directory(rebuilt_directory);
            nasdaq_decoder_.rebind_directory(rebuilt_directory);
            return true;
        });

    if (result == core::ChannelRebuildCoordinator::CommitResult::Committed) {
        state_blocked_ = false;
        ++stats_.rebuilt_states_adopted;
    } else {
        ++stats_.rebuilt_states_rejected;
    }
    refresh_sequence_stats();
    return result;
}

uint64_t IngestionPipeline::process_file(const std::string& pcap_path) {
    METHOD_TRACE("IngestionPipeline::process_file");
    PcapReader reader(pcap_path);
    const uint8_t* frame;
    uint32_t frame_len;
    uint64_t timestamp;

    while (reader.get_next_packet(frame, frame_len, timestamp)) {
        net::UdpPayloadView udp;
        const uint64_t parse_start = profiling_.enabled ? util::RdtscClock::start() : 0;
        const auto frame_result = net::extract_udp_payload(
            frame, frame_len, udp, profiling_.validate_network_checksums);
        if (!frame_result.is_udp()) [[unlikely]] {
            if (parse_start != 0) core::latency_profiler().record(
                core::LatencyStage::PARSE, util::RdtscClock::stop() - parse_start);
            ++stats_.packets_read;
            if (frame_result.disposition == net::FrameDisposition::Malformed) {
                ++stats_.network_frames_malformed;
            } else {
                ++stats_.packets_not_udp;
                if (frame_result.error == net::FrameParseError::UnsupportedFragment) {
                    ++stats_.fragmented_packets;
                }
            }
            continue;
        }
        const bool address_family_matches =
            (!expected_source_ipv4_ && !expected_destination_ipv4_) ||
            udp.ip_version == 4;
        const bool endpoint_matches = address_family_matches &&
            address_matches(udp.source_address, expected_source_ipv4_) &&
            address_matches(udp.destination_address, expected_destination_ipv4_) &&
            (profiling_.expected_source_port == 0 ||
             udp.source_port == profiling_.expected_source_port) &&
            (profiling_.expected_destination_port == 0 ||
             udp.destination_port == profiling_.expected_destination_port);
        if (!endpoint_matches) {
            ++stats_.packets_read;
            ++stats_.packets_wrong_endpoint;
            continue;
        }

        if (parse_start != 0) core::latency_profiler().record(
            core::LatencyStage::PARSE, util::RdtscClock::stop() - parse_start);
        (void)process_mold_packet(udp.data, udp.length,
            lob::domain::CaptureTimestamp{timestamp});
    }

    refresh_sequence_stats();
    if (profiling_.metrics != nullptr) {
        profiling_.metrics->set_ingestion(
            stats_.packets_read, stats_.itch_messages_decoded,
            stats_.itch_messages_malformed, stats_.sequence.gaps,
            stats_.sequence.duplicates, stats_.sequence.recovered_messages,
            stats_.sessions_seen, stats_.normalized_events_committed,
            stats_.persistence_failures);
    }
    if (profiling_.print_final_report && profiling_.report_stream != nullptr) {
        core::latency_profiler().print_report(*profiling_.report_stream, "[LATENCY FINAL]");
    }
    return stats_.itch_messages_decoded;
}

net::SequenceEvent IngestionPipeline::retry_session(std::string_view session) {
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t* data,
            std::uint16_t length) {
            const auto* tracker = sequence_tracker_.find(session);
            const auto metadata = tracker == nullptr
                ? std::optional<std::uint64_t>{}
                : tracker->current_delivery_metadata();
            const auto capture_timestamp = metadata
                ? std::optional<lob::domain::CaptureTimestamp>{
                      lob::domain::CaptureTimestamp{*metadata}}
                : std::nullopt;
            return decode_and_apply(
                session, sequence, data, length, capture_timestamp, true);
        };
    const auto event = sequence_tracker_.retry_recovery(session, handler);
    if (profiling_.enforce_session_identity) {
        const auto* tracker = sequence_tracker_.find(session);
        if (tracker != nullptr &&
            tracker->state() == net::SessionSequenceState::Closed) {
            (void)session_guard_.mark_closed(session);
        }
    }
    if (event == net::SequenceEvent::GAP_RECOVERED &&
        sequence_tracker_.all_sessions_authoritative() &&
        engine_->validity() == lob::domain::StateValidity::Recovering) {
        const auto result = engine_->complete_recovery();
        if (result.status() != lob::domain::TransitionStatus::Applied) {
            state_blocked_ = true;
            ++stats_.quarantine_events;
            if (profiling_.interpretation_export_gate != nullptr)
                profiling_.interpretation_export_gate->note_quarantined();
        }
        else if (profiling_.interpretation_export_gate != nullptr) {
            profiling_.interpretation_export_gate->note_gap_recovered();
        }
    } else if (event == net::SequenceEvent::RECOVERY_FAILED ||
               event == net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED) {
        const auto session_id = lob::domain::SessionId::from_text(session);
        if (session_id && !state_blocked_) {
            const lob::domain::ProcessingError failure{
                {{profiling_.feed_id, profiling_.channel_id,
                  *session_id, profiling_.trading_day},
                 lob::domain::FeedSequence{0},
                 lob::domain::ExchangeTimestamp{0}, std::nullopt,
                 std::nullopt},
                event == net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED
                    ? lob::domain::ErrorCode::CapacityExhausted
                    : lob::domain::ErrorCode::RecoveryFailed,
                lob::domain::ErrorClass::StateThreatening,
                lob::domain::ErrorScope::Session,
                std::nullopt, std::nullopt, std::nullopt,
                engine_->validity(),
                lob::domain::StateValidity::Quarantined};
            const auto result = engine_->handle_error(failure);
            state_blocked_ = true;
            ++stats_.quarantine_events;
            if (profiling_.interpretation_export_gate != nullptr) {
                profiling_.interpretation_export_gate->note_quarantined();
                (void)profiling_.interpretation_export_gate
                    ->publish_processing_error(failure, result);
                (void)profiling_.interpretation_export_gate->publish_control(
                    core::InterpretationControlKind::Quarantined,
                    failure.context, result.validity_before(),
                    result.validity_after(), failure.code);
            }
        }
    }
    refresh_sequence_stats();
    return event;
}

bool IngestionPipeline::process_mold_packet(
    const uint8_t* payload, uint32_t length,
    std::optional<lob::domain::CaptureTimestamp> capture_timestamp) {
    METHOD_TRACE("IngestionPipeline::process_mold_packet");
    ++stats_.packets_read;
    net::MoldPacketView mold_packet;
    if (net::parse_mold_packet(payload, length, mold_packet) !=
        net::MoldParseError::None) {
        ++stats_.mold_packets_malformed;
        return false;
    }

    const std::string_view session = mold_packet.session;
    const auto session_id = lob::domain::SessionId::from_text(session);
    if (!session_id) {
        ++stats_.mold_packets_malformed;
        return false;
    }
    const auto source_context = [&](uint64_t sequence) {
        return lob::domain::SourceContext{
            {profiling_.feed_id, profiling_.channel_id, *session_id,
             profiling_.trading_day},
            lob::domain::FeedSequence{sequence}, lob::domain::ExchangeTimestamp{0},
            capture_timestamp, std::nullopt};
    };
    const net::ReplayMessageHandler replay_handler =
        [&](uint64_t sequence, const uint8_t* data, uint16_t message_length) {
            return decode_and_apply(
                session, sequence, data, message_length, capture_timestamp, false);
        };
    const net::ReplayMessageHandler live_delivery_handler =
        [&](uint64_t sequence, const uint8_t* data, uint16_t message_length) {
            const auto* tracker = sequence_tracker_.find(session);
            const auto metadata = tracker == nullptr
                ? std::optional<std::uint64_t>{}
                : tracker->current_delivery_metadata();
            const auto delivered_capture_timestamp = metadata
                ? std::optional<lob::domain::CaptureTimestamp>{
                      lob::domain::CaptureTimestamp{*metadata}}
                : std::nullopt;
            return decode_and_apply(
                session, sequence, data, message_length,
                delivered_capture_timestamp, false);
        };
    const auto finalize_packet = [&] {
        refresh_sequence_stats();
        if (profiling_.metrics != nullptr) {
            profiling_.metrics->set_ingestion(
                stats_.packets_read, stats_.itch_messages_decoded,
                stats_.itch_messages_malformed, stats_.sequence.gaps,
                stats_.sequence.duplicates, stats_.sequence.recovered_messages,
                stats_.sessions_seen, stats_.normalized_events_committed,
                stats_.persistence_failures);
        }
        if (profiling_.on_packet) profiling_.on_packet();
    };
    if (profiling_.enforce_session_identity) {
        const auto identity_event = session_guard_.observe(session);
        if (identity_event ==
                net::SessionIdentityGuard::Event::InvalidSession) {
            ++stats_.mold_packets_malformed;
            finalize_packet();
            return false;
        }
        if (identity_event ==
                net::SessionIdentityGuard::Event::ReplacementDetected ||
            identity_event ==
                net::SessionIdentityGuard::Event::ReplacementBlocked) {
            if (identity_event ==
                    net::SessionIdentityGuard::Event::ReplacementDetected &&
                !state_blocked_) {
                const lob::domain::ProcessingError replacement{
                    source_context(mold_packet.first_sequence),
                    lob::domain::ErrorCode::SessionIdentityChanged,
                    lob::domain::ErrorClass::StateThreatening,
                    lob::domain::ErrorScope::Session,
                    std::nullopt, std::nullopt, std::nullopt,
                    engine_->validity(),
                    lob::domain::StateValidity::Quarantined};
                (void)engine_->handle_error(replacement);
                state_blocked_ = true;
                ++stats_.quarantine_events;
                if (profiling_.interpretation_export_gate != nullptr) {
                    profiling_.interpretation_export_gate->note_session_replacement();
                    (void)profiling_.interpretation_export_gate->publish_control(
                        core::InterpretationControlKind::SessionReplacement,
                        replacement.context, replacement.validity_before,
                        replacement.validity_after, replacement.code);
                }
            }
            finalize_packet();
            return true;
        }
    }
    const auto mark_forward_gap = [&](std::uint64_t observed_sequence) {
        const auto* tracker = sequence_tracker_.find(session);
        const auto validity = engine_->validity();
        if (tracker == nullptr || !tracker->sequence_initialized() ||
            tracker->state() != net::SessionSequenceState::Active ||
            observed_sequence <= tracker->expected_sequence() ||
            validity == lob::domain::StateValidity::Recovering ||
            validity == lob::domain::StateValidity::Rebuilding ||
            validity == lob::domain::StateValidity::Quarantined ||
            validity == lob::domain::StateValidity::Closed) {
            return;
        }
        const lob::domain::ProcessingError gap{
            source_context(observed_sequence),
            lob::domain::ErrorCode::ForwardSequenceGap,
            lob::domain::ErrorClass::RecoverableAnomaly,
            lob::domain::ErrorScope::Session,
            lob::domain::FeedSequence{tracker->expected_sequence()},
            std::nullopt, std::nullopt, validity,
            lob::domain::StateValidity::Recovering};
        const auto result = engine_->handle_error(gap);
        if (profiling_.interpretation_export_gate != nullptr) {
            profiling_.interpretation_export_gate->note_gap_detected();
            (void)profiling_.interpretation_export_gate->publish_control(
                core::InterpretationControlKind::GapDetected, gap.context,
                result.validity_before(), result.validity_after(), gap.code);
        }
    };
    const auto complete_synchronous_recovery = [&](net::SequenceEvent event) {
        if (event != net::SequenceEvent::GAP_RECOVERED ||
            engine_->validity() != lob::domain::StateValidity::Recovering ||
            !sequence_tracker_.all_sessions_authoritative()) {
            return;
        }
        const auto result = engine_->complete_recovery();
        if (result.status() != lob::domain::TransitionStatus::Applied) {
            state_blocked_ = true;
            ++stats_.quarantine_events;
            if (profiling_.interpretation_export_gate != nullptr) {
                profiling_.interpretation_export_gate->note_quarantined();
                (void)profiling_.interpretation_export_gate->publish_control(
                    core::InterpretationControlKind::Quarantined,
                    source_context(mold_packet.first_sequence),
                    result.validity_before(), result.validity_after());
            }
        } else if (profiling_.interpretation_export_gate != nullptr) {
            profiling_.interpretation_export_gate->note_gap_recovered();
            (void)profiling_.interpretation_export_gate->publish_control(
                core::InterpretationControlKind::GapRecovered,
                source_context(mold_packet.first_sequence),
                result.validity_before(), result.validity_after());
        }
    };

    if (mold_packet.kind != net::MoldPacketKind::Data) {
        const bool end_of_session =
            mold_packet.kind == net::MoldPacketKind::EndOfSession;
        if (end_of_session) ++stats_.end_of_sessions;
        else ++stats_.heartbeats;
        mark_forward_gap(mold_packet.first_sequence);
        const auto event = sequence_tracker_.on_control(
            session, mold_packet.first_sequence, end_of_session,
            replay_handler);
        complete_synchronous_recovery(event);
        if (profiling_.enforce_session_identity) {
            const auto* tracker = sequence_tracker_.find(session);
            if (tracker != nullptr &&
                tracker->state() == net::SessionSequenceState::Closed) {
                (void)session_guard_.mark_closed(session);
            }
        }
        if (event == net::SequenceEvent::RECOVERY_PENDING) {
            ++stats_.recovery_pending_events;
            if (profiling_.on_recovery_pending) {
                profiling_.on_recovery_pending(session);
            }
            if (engine_->validity() == lob::domain::StateValidity::Valid) {
                const auto* tracker = sequence_tracker_.find(session);
                const lob::domain::ProcessingError gap{
                    source_context(mold_packet.first_sequence),
                    lob::domain::ErrorCode::ForwardSequenceGap,
                    lob::domain::ErrorClass::RecoverableAnomaly,
                    lob::domain::ErrorScope::Session,
                    tracker == nullptr
                        ? std::optional<lob::domain::FeedSequence>{}
                        : std::optional<lob::domain::FeedSequence>{
                              lob::domain::FeedSequence{
                                  tracker->last_gap_from()}},
                    std::nullopt, std::nullopt, engine_->validity(),
                    lob::domain::StateValidity::Recovering};
                const auto result = engine_->handle_error(gap);
                if (profiling_.interpretation_export_gate != nullptr) {
                    profiling_.interpretation_export_gate->note_gap_detected();
                    (void)profiling_.interpretation_export_gate
                        ->publish_processing_error(gap, result);
                    (void)profiling_.interpretation_export_gate->publish_control(
                        core::InterpretationControlKind::ResyncRequired,
                        gap.context, result.validity_before(),
                        result.validity_after(), gap.code);
                }
            }
        } else if (event == net::SequenceEvent::RECOVERY_FAILED ||
                   event == net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED) {
            ++stats_.messages_skipped_after_gap;
            if (!state_blocked_) {
                const lob::domain::ProcessingError failure{
                    source_context(mold_packet.first_sequence),
                    event == net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED
                        ? lob::domain::ErrorCode::CapacityExhausted
                        : lob::domain::ErrorCode::RecoveryFailed,
                    lob::domain::ErrorClass::StateThreatening,
                    lob::domain::ErrorScope::Session,
                    std::nullopt, std::nullopt, std::nullopt,
                    engine_->validity(),
                    lob::domain::StateValidity::Quarantined};
                const auto result = engine_->handle_error(failure);
                ++stats_.quarantine_events;
                state_blocked_ = true;
                if (profiling_.interpretation_export_gate != nullptr) {
                    profiling_.interpretation_export_gate->note_quarantined();
                    (void)profiling_.interpretation_export_gate
                        ->publish_processing_error(failure, result);
                    (void)profiling_.interpretation_export_gate->publish_control(
                        core::InterpretationControlKind::Quarantined,
                        failure.context, result.validity_before(),
                        result.validity_after(), failure.code);
                }
            }
        } else if (event == net::SequenceEvent::GAP_DETECTED) {
            const auto* tracker = sequence_tracker_.find(session);
            const lob::domain::ProcessingError gap{
                source_context(mold_packet.first_sequence),
                lob::domain::ErrorCode::ForwardSequenceGap,
                lob::domain::ErrorClass::RecoverableAnomaly,
                lob::domain::ErrorScope::Session,
                tracker == nullptr
                    ? std::optional<lob::domain::FeedSequence>{}
                    : std::optional<lob::domain::FeedSequence>{
                          lob::domain::FeedSequence{tracker->last_gap_from()}},
                std::nullopt, std::nullopt, engine_->validity(),
                lob::domain::StateValidity::Recovering};
            const auto result = engine_->handle_error(gap);
            if (profiling_.interpretation_export_gate != nullptr) {
                profiling_.interpretation_export_gate->note_gap_detected();
                (void)profiling_.interpretation_export_gate
                    ->publish_processing_error(gap, result);
                (void)profiling_.interpretation_export_gate->publish_control(
                    core::InterpretationControlKind::ResyncRequired,
                    gap.context, result.validity_before(),
                    result.validity_after(), gap.code);
            }
        }
        finalize_packet();
        return true;
    }

    net::for_each_mold_message(mold_packet,
        [&](const net::MoldMessageView& message) {
            const uint64_t start = profiling_.enabled ? util::RdtscClock::start() : 0;
            const bool buffered_path = profiling_.buffer_during_recovery &&
                profiling_.gap_policy == GapPolicy::STOP_ON_GAP;
            mark_forward_gap(message.sequence_number);
            const auto event = buffered_path
                ? sequence_tracker_.on_live_message(
                      session, message.sequence_number, message.data,
                      message.length,
                      capture_timestamp
                          ? std::optional<std::uint64_t>{
                                capture_timestamp->value()}
                          : std::nullopt,
                      live_delivery_handler)
                : sequence_tracker_.on_message(
                      session, message.sequence_number, replay_handler);
            complete_synchronous_recovery(event);
            if (event == net::SequenceEvent::DUPLICATE) [[unlikely]] return;
            if (event == net::SequenceEvent::RECOVERY_PENDING) {
                ++stats_.recovery_pending_events;
                if (profiling_.on_recovery_pending) {
                    profiling_.on_recovery_pending(session);
                }
                if (engine_->validity() == lob::domain::StateValidity::Valid) {
                    const auto* tracker = sequence_tracker_.find(session);
                    const lob::domain::ProcessingError gap{
                        source_context(message.sequence_number),
                        lob::domain::ErrorCode::ForwardSequenceGap,
                        lob::domain::ErrorClass::RecoverableAnomaly,
                        lob::domain::ErrorScope::Session,
                        tracker == nullptr
                            ? std::optional<lob::domain::FeedSequence>{}
                            : std::optional<lob::domain::FeedSequence>{
                                  lob::domain::FeedSequence{
                                      tracker->last_gap_from()}},
                        std::nullopt, std::nullopt, engine_->validity(),
                        lob::domain::StateValidity::Recovering};
                    const auto result = engine_->handle_error(gap);
                    if (profiling_.interpretation_export_gate != nullptr) {
                        profiling_.interpretation_export_gate->note_gap_detected();
                        (void)profiling_.interpretation_export_gate
                            ->publish_processing_error(gap, result);
                        (void)profiling_.interpretation_export_gate
                            ->publish_control(
                                core::InterpretationControlKind::ResyncRequired,
                                gap.context, result.validity_before(),
                                result.validity_after(), gap.code);
                    }
                }
                return;
            }
            if (event == net::SequenceEvent::RECOVERY_FAILED ||
                event == net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED ||
                event == net::SequenceEvent::SESSION_QUARANTINED ||
                event == net::SequenceEvent::SESSION_CLOSED ||
                event == net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED) {
                ++stats_.messages_skipped_after_gap;
                if (!state_blocked_ &&
                    (event == net::SequenceEvent::RECOVERY_FAILED ||
                     event == net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED ||
                     event == net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED)) {
                    const lob::domain::ProcessingError failure{
                        source_context(message.sequence_number),
                        (event == net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED ||
                         event == net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED)
                            ? lob::domain::ErrorCode::CapacityExhausted
                            : lob::domain::ErrorCode::RecoveryFailed,
                        lob::domain::ErrorClass::StateThreatening,
                        lob::domain::ErrorScope::Session,
                        std::nullopt, std::nullopt, std::nullopt,
                        engine_->validity(),
                        lob::domain::StateValidity::Quarantined};
                    const auto result = engine_->handle_error(failure);
                    ++stats_.quarantine_events;
                    state_blocked_ = true;
                    if (profiling_.interpretation_export_gate != nullptr) {
                        profiling_.interpretation_export_gate->note_quarantined();
                        (void)profiling_.interpretation_export_gate
                            ->publish_processing_error(failure, result);
                        (void)profiling_.interpretation_export_gate
                            ->publish_control(
                                core::InterpretationControlKind::Quarantined,
                                failure.context, result.validity_before(),
                                result.validity_after(), failure.code);
                    }
                }
                return;
            }
            if (state_blocked_) {
                ++stats_.messages_skipped_invalid_state;
                return;
            }
            if (event == net::SequenceEvent::GAP_DETECTED) {
                const auto* tracker = sequence_tracker_.find(session);
                const lob::domain::ProcessingError gap{
                    source_context(message.sequence_number),
                    lob::domain::ErrorCode::ForwardSequenceGap,
                    lob::domain::ErrorClass::RecoverableAnomaly,
                    lob::domain::ErrorScope::Session,
                    tracker == nullptr
                        ? std::optional<lob::domain::FeedSequence>{}
                        : std::optional<lob::domain::FeedSequence>{
                              lob::domain::FeedSequence{
                                  tracker->last_gap_from()}},
                    std::nullopt, std::nullopt, engine_->validity(),
                    lob::domain::StateValidity::Recovering};
                const auto result = engine_->handle_error(gap);
                if (profiling_.interpretation_export_gate != nullptr) {
                    profiling_.interpretation_export_gate->note_gap_detected();
                    (void)profiling_.interpretation_export_gate->publish_control(
                        core::InterpretationControlKind::GapDetected,
                        gap.context, result.validity_before(),
                        result.validity_after(), gap.code);
                }
            }
            if (!buffered_path) {
                (void)decode_and_apply(
                    session, message.sequence_number, message.data,
                    message.length, capture_timestamp, false);
            }
            if (start != 0) core::latency_profiler().record(
                core::LatencyStage::END_TO_END, util::RdtscClock::stop() - start);
            if (profiling_.periodic_report_messages != 0 &&
                stats_.itch_messages_decoded % profiling_.periodic_report_messages == 0 &&
                profiling_.report_stream != nullptr) {
                core::latency_profiler().print_report(*profiling_.report_stream,
                    "[LATENCY PERIODIC] after " + std::to_string(stats_.itch_messages_decoded) + " messages");
            }
        });
    finalize_packet();
    return true;
}
