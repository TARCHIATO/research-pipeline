#include "core/ChannelRebuildOwner.h"

#include <string>
#include <utility>

#include "net/MoldUdp64.h"

namespace core {

ChannelRebuildOwner::ChannelRebuildOwner(
    net::IGapRecoveryClient& recovery,
    IngestionPipeline::ProfilingConfig pipeline_config,
    PublicationChannel* publication_channel,
    EngineConfig engine_config,
    ChannelRebuildCoordinator::Config coordinator_config)
    : recovery_(recovery), pipeline_config_(std::move(pipeline_config)),
      publication_channel_(publication_channel), engine_config_(engine_config),
      coordinator_config_(coordinator_config) {}

ChannelRebuildOwner::BeginResult ChannelRebuildOwner::begin(
    IngestionPipeline& active_pipeline,
    std::uint64_t first_sequence,
    std::uint64_t now_ns) noexcept {
    if (state_ == State::Building || state_ == State::Verified) {
        return BeginResult::Busy;
    }

    try {
        auto coordinator = std::make_unique<ChannelRebuildCoordinator>(
            coordinator_config_);
        if (active_pipeline.request_channel_rebuild(*coordinator, now_ns) !=
            ChannelRebuildCoordinator::RequestResult::Started) {
            return BeginResult::InvalidGuard;
        }

        auto engine = std::make_unique<LobEngine>(
            engine_config_.initial_order_capacity,
            engine_config_.active_order_capacity, nullptr,
            engine_config_.participant_position_capacity,
            engine_config_.match_capacity);
        auto directory = std::make_unique<protocol::StockDirectory>();
        auto shadow_config = pipeline_config_;
        shadow_config.expected_session =
            std::string(coordinator->replacement_session());
        shadow_config.enforce_session_identity = true;
        shadow_config.gap_policy = IngestionPipeline::GapPolicy::STOP_ON_GAP;
        shadow_config.buffer_during_recovery = false;
        shadow_config.metrics = nullptr;
        shadow_config.on_packet = {};
        shadow_config.on_recovery_pending = {};
        shadow_config.print_final_report = false;
        shadow_config.report_stream = nullptr;
        auto pipeline = std::make_unique<IngestionPipeline>(
            recovery_, *engine, *directory, std::move(shadow_config));

        if (coordinator->begin(first_sequence, now_ns) !=
            ChannelRebuildCoordinator::StepResult::Accepted) {
            fail();
            return BeginResult::CoordinatorRejected;
        }
        coordinator_ = std::move(coordinator);
        shadow_engine_ = std::move(engine);
        shadow_directory_ = std::move(directory);
        shadow_pipeline_ = std::move(pipeline);
        state_ = State::Building;
        ++stats_.rebuilds_started;
        return BeginResult::Started;
    } catch (...) {
        fail();
        return BeginResult::AllocationFailure;
    }
}

ChannelRebuildOwner::IngestResult ChannelRebuildOwner::ingest_packet(
    const std::uint8_t* payload,
    std::uint32_t length,
    std::uint64_t now_ns,
    std::optional<lob::domain::CaptureTimestamp> capture_timestamp) noexcept {
    if (state_ != State::Building || coordinator_ == nullptr ||
        shadow_pipeline_ == nullptr) {
        return IngestResult::InvalidState;
    }
    if (coordinator_->check_deadline(now_ns) !=
        ChannelRebuildCoordinator::StepResult::Accepted) {
        fail();
        return IngestResult::CoordinatorRejected;
    }

    net::MoldPacketView packet;
    if (net::parse_mold_packet(payload, length, packet) !=
        net::MoldParseError::None) {
        fail();
        return IngestResult::MalformedPacket;
    }
    if (packet.session != coordinator_->replacement_session()) {
        fail();
        return IngestResult::WrongSession;
    }
    if (packet.first_sequence != coordinator_->next_sequence()) {
        fail();
        return IngestResult::NonContiguous;
    }
    if (packet.kind == net::MoldPacketKind::Data &&
        coordinator_->record_batch(
            packet.first_sequence, packet.message_count, now_ns) !=
            ChannelRebuildCoordinator::StepResult::Accepted) {
        fail();
        return IngestResult::CoordinatorRejected;
    }

    const auto before = shadow_pipeline_->stats();
    try {
        if (!shadow_pipeline_->process_mold_packet(
                payload, length, capture_timestamp)) {
            fail();
            return IngestResult::DecodeRejected;
        }
    } catch (...) {
        fail();
        return IngestResult::DecodeRejected;
    }
    const auto& after = shadow_pipeline_->stats();
    const std::uint64_t expected_messages =
        packet.kind == net::MoldPacketKind::Data ? packet.message_count : 0;
    if (after.itch_messages_decoded - before.itch_messages_decoded !=
            expected_messages ||
        after.itch_messages_malformed != before.itch_messages_malformed ||
        after.itch_messages_unsupported != before.itch_messages_unsupported ||
        after.transitions_rejected != before.transitions_rejected ||
        after.quarantine_events != before.quarantine_events) {
        fail();
        return IngestResult::DecodeRejected;
    }
    ++stats_.packets_ingested;
    stats_.messages_ingested += expected_messages;
    return IngestResult::Accepted;
}

ChannelRebuildOwner::FinishResult ChannelRebuildOwner::finish(
    std::uint64_t advertised_next_sequence,
    std::uint64_t now_ns) noexcept {
    if (state_ != State::Building || coordinator_ == nullptr ||
        shadow_engine_ == nullptr || shadow_pipeline_ == nullptr) {
        return FinishResult::InvalidState;
    }
    const auto completed = coordinator_->complete_source(
        advertised_next_sequence, now_ns);
    if (completed != ChannelRebuildCoordinator::StepResult::Accepted) {
        fail();
        return completed ==
                ChannelRebuildCoordinator::StepResult::PositionMismatch
            ? FinishResult::PositionMismatch
            : FinishResult::CoordinatorRejected;
    }

    const auto consistency = shadow_engine_->check_consistency();
    const auto digest = shadow_engine_->state_digest();
    const bool authoritative = shadow_pipeline_->all_sessions_authoritative() &&
        shadow_engine_->validity() == lob::domain::StateValidity::Valid;
    if (!digest || !consistency.valid() || !authoritative) {
        (void)coordinator_->verify(
            advertised_next_sequence, authoritative,
            consistency.valid(), digest.value_or(StateDigest{}));
        fail();
        return FinishResult::InvalidStateEvidence;
    }
    if (coordinator_->verify(
            advertised_next_sequence, true, true, *digest) !=
        ChannelRebuildCoordinator::StepResult::Accepted) {
        fail();
        return FinishResult::CoordinatorRejected;
    }
    state_ = State::Verified;
    ++stats_.rebuilds_verified;
    return FinishResult::Verified;
}

ChannelRebuildCoordinator::CommitResult ChannelRebuildOwner::commit(
    IngestionPipeline& active_pipeline) noexcept {
    if (state_ != State::Verified || coordinator_ == nullptr ||
        shadow_engine_ == nullptr || shadow_directory_ == nullptr) {
        return ChannelRebuildCoordinator::CommitResult::InvalidState;
    }
    shadow_engine_->set_publication_channel(publication_channel_);
    ChannelRebuildCoordinator::CommitResult result;
    try {
        result = active_pipeline.commit_rebuilt_state(
            *coordinator_, *shadow_engine_, *shadow_directory_);
    } catch (...) {
        fail();
        return ChannelRebuildCoordinator::CommitResult::SwapException;
    }
    if (result == ChannelRebuildCoordinator::CommitResult::Committed) {
        shadow_pipeline_.reset();
        adopted_engine_.reset();
        adopted_directory_.reset();
        adopted_engine_ = std::move(shadow_engine_);
        adopted_directory_ = std::move(shadow_directory_);
        state_ = State::Adopted;
        ++stats_.rebuilds_adopted;
    } else if (result !=
               ChannelRebuildCoordinator::CommitResult::SwapRejected) {
        fail();
    }
    return result;
}

void ChannelRebuildOwner::fail() noexcept {
    state_ = State::Failed;
    ++stats_.failures;
}

}  // namespace core
