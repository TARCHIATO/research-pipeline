#include "net/UnixInterpretationRecoveryClient.h"

#include <utility>

namespace net {

using core::interpretation::ControlRequestKind;
using core::interpretation::ControlResponseStatus;
using core::interpretation::InterpretationControlRequest;
using core::InterpretationEvent;
using core::interpretation::RecoveryAction;
using core::interpretation::RecoveryDecision;
using core::interpretation::RecoveryError;
using core::interpretation::RecoveryState;
using core::interpretation::ReplayConsumeResult;

UnixInterpretationRecoveryClient::UnixInterpretationRecoveryClient(Config config)
    : config_(std::move(config)),
      data_({config_.data_path, config_.decoder}),
      control_({config_.control_path,
                core::interpretation::ProtocolCodec::maximum_frame_size}),
      recovery_({config_.decoder.consumer.require_snapshot_before_events}) {}

UnixInterpretationRecoveryClient::~UnixInterpretationRecoveryClient() {
    shutdown();
}

void UnixInterpretationRecoveryClient::set_error(
    UnixRecoveryClientError code, const char* message) noexcept {
    last_error_code_ = code;
    last_error_ = message;
}

std::uint64_t UnixInterpretationRecoveryClient::next_request_id() noexcept {
    const auto value = next_request_id_++;
    if (next_request_id_ == 0) next_request_id_ = 1;
    return value == 0 ? next_request_id_++ : value;
}

bool UnixInterpretationRecoveryClient::connect() {
    if (shutdown_) {
        set_error(UnixRecoveryClientError::Closed,
                  "interpretation recovery client is shut down");
        return false;
    }
    data_.close();
    control_.close();
    recovery_ = core::interpretation::InterpretationRecoveryStateMachine(
        {config_.decoder.consumer.require_snapshot_before_events});
    next_request_id_ = 1;
    recovery_cycle_active_ = false;
    last_error_.clear();
    last_error_code_ = UnixRecoveryClientError::None;
    stats_ = {};

    if (config_.data_path.empty() || config_.control_path.empty() ||
        config_.replay_path.empty() || config_.request_timeout_ms == 0 ||
        config_.maximum_replay_response_bytes <
            core::interpretation::ProtocolCodec::frame_header_size) {
        set_error(UnixRecoveryClientError::InvalidConfiguration,
                  "invalid Unix interpretation recovery configuration");
        return false;
    }
    if (!data_.connect()) {
        set_error(UnixRecoveryClientError::DataConnectFailed,
                  "failed to connect interpretation data endpoint");
        return false;
    }
    if (!control_.connect()) {
        data_.close();
        set_error(UnixRecoveryClientError::ControlConnectFailed,
                  "failed to connect interpretation control endpoint");
        return false;
    }
    return true;
}

UnixRecoveryPollResult UnixInterpretationRecoveryClient::execute(
    RecoveryDecision decision, UnixRecoveryPollResult result) {
    for (;;) {
        result.decision = decision;
        if (decision.action == RecoveryAction::None) return result;
        if (decision.action == RecoveryAction::Stop) {
            if (result.error == UnixRecoveryClientError::None) {
                set_error(UnixRecoveryClientError::InvalidState,
                          "interpretation recovery state machine stopped");
                result.error = last_error_code_;
                ++stats_.failures;
            }
            return result;
        }
        if (decision.action == RecoveryAction::RequestSnapshot) {
            result.snapshot_required = true;
            ++stats_.snapshot_fallbacks;
            ++stats_.snapshot_requests;
            const auto started = recovery_.mark_snapshot_request_started();
            if (started.action == RecoveryAction::Stop) {
                set_error(UnixRecoveryClientError::InvalidState,
                          "snapshot request started from an invalid recovery state");
                result.error = last_error_code_;
                ++stats_.failures;
                return execute(started, std::move(result));
            }

            InterpretationControlRequest request{};
            request.request_id = next_request_id();
            request.kind = ControlRequestKind::RequestResynchronization;
            request.last_kinetic_sequence = decision.sequence;
            auto response = control_.request(request, config_.request_timeout_ms);
            if (!response) {
                core::interpretation::InterpretationControlResponse rejected{};
                rejected.request_id = request.request_id;
                rejected.status = ControlResponseStatus::Rejected;
                decision = recovery_.observe_snapshot_request(rejected);
                set_error(UnixRecoveryClientError::SnapshotRequestFailed,
                          "interpretation snapshot request failed");
                result.error = last_error_code_;
                ++stats_.snapshot_request_failures;
                ++stats_.failures;
                continue;
            }
            decision = recovery_.observe_snapshot_request(*response);
            if (decision.action == RecoveryAction::None) {
                data_.decoder().delivery().reset();
                result.snapshot_requested = true;
                result.error = UnixRecoveryClientError::None;
                last_error_code_ = UnixRecoveryClientError::None;
                last_error_.clear();
                return result;
            }
            set_error(UnixRecoveryClientError::SnapshotRequestFailed,
                      "interpretation snapshot request was rejected");
            result.error = last_error_code_;
            ++stats_.snapshot_request_failures;
            ++stats_.failures;
            continue;
        }
        if (decision.action == RecoveryAction::RequestReplay) {
            recovery_cycle_active_ = true;
            result.replay_attempted = true;
            ++stats_.replay_requests;
            const auto started = recovery_.mark_replay_started();
            if (started.action == RecoveryAction::Stop) {
                set_error(UnixRecoveryClientError::InvalidState,
                          "replay started from an invalid recovery state");
                result.error = last_error_code_;
                ++stats_.failures;
                return execute(started, std::move(result));
            }

            UnixInterpretationReplayClient replay(
                {config_.replay_path, config_.maximum_replay_response_bytes});
            ReplayConsumeResult consumed{};
            std::uint64_t request_id = next_request_id();
            if (!replay.connect()) {
                consumed.snapshot_required = true;
                ++stats_.replay_transport_failures;
                set_error(UnixRecoveryClientError::ReplayConnectFailed,
                          "failed to connect interpretation replay endpoint");
                result.error = last_error_code_;
            } else {
                InterpretationControlRequest request{};
                request.request_id = request_id;
                request.kind = ControlRequestKind::RequestReplay;
                request.last_kinetic_sequence = decision.sequence;
                const auto response = replay.request(
                    request, config_.request_timeout_ms);
                if (!response) {
                    consumed.snapshot_required = true;
                    ++stats_.replay_transport_failures;
                    set_error(UnixRecoveryClientError::ReplayRequestFailed,
                              "interpretation replay request failed");
                    result.error = last_error_code_;
                } else {
                    consumed = data_.decoder().consumer().apply_replay(
                        request_id, response->response, response->frames);
                    if (consumed.recovered) {
                        auto& delivery = data_.decoder().delivery();
                        bool delivered = delivery.begin_replay(
                            response->response);
                        for (const auto& frame : response->frames) {
                            if (!delivered) break;
                            const auto decoded =
                                core::interpretation::ProtocolCodec::decode_one(
                                    frame);
                            const auto* event = decoded
                                ? std::get_if<InterpretationEvent>(
                                      &*decoded.payload)
                                : nullptr;
                            delivered = decoded &&
                                decoded.type ==
                                    core::interpretation::FrameType::Event &&
                                event != nullptr &&
                                delivery.replay_event(*event);
                            if (!delivered) delivery.fail_generation();
                        }
                        if (delivered) delivered = delivery.commit_replay();
                        if (delivered) {
                            result.recovered = true;
                            result.error = UnixRecoveryClientError::None;
                            last_error_code_ = UnixRecoveryClientError::None;
                            last_error_.clear();
                            ++stats_.replay_successes;
                            stats_.replay_frames_applied +=
                                consumed.frames_applied;
                        } else {
                            delivery.fail_generation();
                            data_.decoder().consumer()
                                .request_resynchronization();
                            consumed.recovered = false;
                            consumed.error = core::interpretation::
                                ConsumerError::ReplayApplicationFailed;
                            consumed.snapshot_required = true;
                            ++stats_.delivery_failures;
                            set_error(
                                UnixRecoveryClientError::ReplayApplicationFailed,
                                "interpretation replay delivery failed");
                            result.error = last_error_code_;
                        }
                    } else if (!consumed.snapshot_required) {
                        set_error(UnixRecoveryClientError::ReplayApplicationFailed,
                                  "interpretation replay application failed");
                        result.error = last_error_code_;
                    }
                }
            }
            decision = recovery_.observe_replay(
                consumed, data_.decoder().consumer().status());
            continue;
        }
        if (decision.action == RecoveryAction::Acknowledge) {
            ++stats_.acknowledgement_requests;
            InterpretationControlRequest request{};
            request.request_id = next_request_id();
            request.kind = ControlRequestKind::Acknowledge;
            request.last_kinetic_sequence = decision.sequence;
            auto response = control_.request(request, config_.request_timeout_ms);
            if (!response) {
                core::interpretation::InterpretationControlResponse rejected{};
                rejected.request_id = request.request_id;
                rejected.status = ControlResponseStatus::Rejected;
                decision = recovery_.observe_acknowledgement(rejected);
                set_error(UnixRecoveryClientError::AcknowledgementFailed,
                          "interpretation acknowledgement request failed");
                result.error = last_error_code_;
                ++stats_.failures;
                continue;
            }
            decision = recovery_.observe_acknowledgement(*response);
            if (decision.action == RecoveryAction::None) {
                result.acknowledged = true;
                ++stats_.acknowledgements;
                if (recovery_cycle_active_) {
                    recovery_cycle_active_ = false;
                    ++stats_.recovery_cycles_completed;
                    ++stats_.live_resumes;
                }
            } else if (decision.error != RecoveryError::None) {
                set_error(UnixRecoveryClientError::AcknowledgementFailed,
                          "interpretation acknowledgement was rejected");
                result.error = last_error_code_;
            }
            continue;
        }

        set_error(UnixRecoveryClientError::InvalidState,
                  "unsupported interpretation recovery action");
        result.error = last_error_code_;
        ++stats_.failures;
        return result;
    }
}

UnixRecoveryPollResult UnixInterpretationRecoveryClient::poll(
    std::uint32_t timeout_ms) {
    UnixRecoveryPollResult result{};
    if (!is_open()) {
        result.error = recovery_.status().state == RecoveryState::Closed
            ? UnixRecoveryClientError::Closed
            : UnixRecoveryClientError::NotConnected;
        set_error(result.error, "interpretation recovery client is not connected");
        return result;
    }
    if (recovery_.status().state == RecoveryState::SnapshotRequired) {
        return execute({RecoveryAction::RequestSnapshot,
                        recovery_.status().last_error,
                        recovery_.status().pending_sequence},
                       std::move(result));
    }
    if (recovery_.status().state != RecoveryState::Live &&
        recovery_.status().state != RecoveryState::AwaitingSnapshot) {
        set_error(UnixRecoveryClientError::InvalidState,
                  "interpretation recovery client cannot poll in this state");
        result.error = last_error_code_;
        return result;
    }

    ++stats_.polls;
    const auto duplicates_before =
        data_.decoder().consumer().status().duplicate_sequences;
    const auto snapshots_before = recovery_.status().snapshots_completed;
    result.stream = data_.poll(timeout_ms);
    auto decision = recovery_.observe_stream(
        result.stream, data_.decoder().consumer().status());
    const auto duplicates_after =
        data_.decoder().consumer().status().duplicate_sequences;
    result.duplicate_live_frames_ignored =
        duplicates_after - duplicates_before;
    stats_.duplicate_live_frames_ignored +=
        result.duplicate_live_frames_ignored;
    if (recovery_.status().snapshots_completed > snapshots_before) {
        result.snapshot_completed = true;
        ++stats_.snapshots_completed;
    }
    if (result.stream.fatal) {
        set_error(UnixRecoveryClientError::StreamFailed,
                  "interpretation data stream failed");
        result.error = last_error_code_;
        ++stats_.failures;
        if (result.stream.error ==
            core::interpretation::StreamError::DeliveryRejected)
            ++stats_.delivery_failures;
    }
    return execute(decision, std::move(result));
}

UnixRecoveryHeartbeatResult UnixInterpretationRecoveryClient::heartbeat(
    std::uint32_t timeout_ms) {
    UnixRecoveryHeartbeatResult result{};
    ++stats_.heartbeat_requests;
    if (!is_open()) {
        result.error = UnixRecoveryClientError::NotConnected;
        set_error(result.error,
                  "interpretation heartbeat requires an open session");
        ++stats_.heartbeat_failures;
        return result;
    }

    InterpretationControlRequest request{};
    request.request_id = next_request_id();
    request.kind = ControlRequestKind::Ping;
    request.last_kinetic_sequence =
        data_.decoder().consumer().status().last_kinetic_sequence;
    const auto effective_timeout = timeout_ms == 0
        ? config_.request_timeout_ms
        : timeout_ms;
    const auto response = control_.request(request, effective_timeout);
    if (!response) {
        result.error = UnixRecoveryClientError::HeartbeatFailed;
        set_error(result.error, "interpretation heartbeat request failed");
        ++stats_.heartbeat_failures;
        return result;
    }
    result.server_kinetic_sequence = response->server_kinetic_sequence;
    result.resync_required = response->resync_required;
    if (response->status != ControlResponseStatus::Ok ||
        response->server_kinetic_sequence < request.last_kinetic_sequence) {
        result.error = UnixRecoveryClientError::HeartbeatInvalidResponse;
        set_error(result.error,
                  "interpretation heartbeat response is inconsistent");
        ++stats_.heartbeat_failures;
        return result;
    }
    if (response->resync_required &&
        recovery_.status().state != RecoveryState::AwaitingSnapshot) {
        result.error =
            UnixRecoveryClientError::ProducerResynchronizationRequired;
        set_error(result.error,
                  "interpretation producer requires resynchronization");
        ++stats_.heartbeat_failures;
        return result;
    }

    ++stats_.heartbeat_successes;
    last_error_code_ = UnixRecoveryClientError::None;
    last_error_.clear();
    return result;
}

void UnixInterpretationRecoveryClient::close() noexcept {
    data_.close();
    data_.decoder().delivery().reset();
    control_.close();
    if (recovery_.status().state != RecoveryState::Closed) recovery_.close();
}

void UnixInterpretationRecoveryClient::shutdown() noexcept {
    if (shutdown_) return;
    data_.close();
    data_.decoder().close();
    control_.close();
    if (recovery_.status().state != RecoveryState::Closed) recovery_.close();
    shutdown_ = true;
}

}  // namespace net
