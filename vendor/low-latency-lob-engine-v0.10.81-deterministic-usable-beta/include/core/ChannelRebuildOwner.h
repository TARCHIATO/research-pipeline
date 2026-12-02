#ifndef CORE_CHANNEL_REBUILD_OWNER_H
#define CORE_CHANNEL_REBUILD_OWNER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "core/ChannelRebuildCoordinator.h"
#include "core/IngestionPipeline.h"
#include "core/PublicationRing.h"

namespace core {

// Single-threaded owner of the isolated state used to rebuild one replacement
// MoldUDP64 session. Trusted source transport remains outside this class; every
// supplied packet is parsed and decoded through the production pipeline.
class ChannelRebuildOwner final {
public:
    struct EngineConfig final {
        std::size_t initial_order_capacity = 1'000'000;
        std::size_t active_order_capacity = 1u << 20;
        std::size_t participant_position_capacity = 0;
        std::size_t match_capacity = 0;
    };

    enum class State : std::uint8_t {
        Idle,
        Building,
        Verified,
        Adopted,
        Failed,
    };

    enum class BeginResult : std::uint8_t {
        Started,
        Busy,
        InvalidGuard,
        AllocationFailure,
        CoordinatorRejected,
    };

    enum class IngestResult : std::uint8_t {
        Accepted,
        InvalidState,
        MalformedPacket,
        WrongSession,
        NonContiguous,
        CoordinatorRejected,
        DecodeRejected,
    };

    enum class FinishResult : std::uint8_t {
        Verified,
        InvalidState,
        PositionMismatch,
        InvalidStateEvidence,
        CoordinatorRejected,
    };

    struct Stats final {
        std::uint64_t rebuilds_started = 0;
        std::uint64_t packets_ingested = 0;
        std::uint64_t messages_ingested = 0;
        std::uint64_t rebuilds_verified = 0;
        std::uint64_t rebuilds_adopted = 0;
        std::uint64_t failures = 0;
    };

    ChannelRebuildOwner(
        net::IGapRecoveryClient& recovery,
        IngestionPipeline::ProfilingConfig pipeline_config,
        PublicationChannel* publication_channel,
        EngineConfig engine_config,
        ChannelRebuildCoordinator::Config coordinator_config);

    [[nodiscard]] BeginResult begin(
        IngestionPipeline& active_pipeline,
        std::uint64_t first_sequence,
        std::uint64_t now_ns) noexcept;

    [[nodiscard]] IngestResult ingest_packet(
        const std::uint8_t* payload,
        std::uint32_t length,
        std::uint64_t now_ns,
        std::optional<lob::domain::CaptureTimestamp> capture_timestamp =
            std::nullopt) noexcept;

    [[nodiscard]] FinishResult finish(
        std::uint64_t advertised_next_sequence,
        std::uint64_t now_ns) noexcept;

    [[nodiscard]] ChannelRebuildCoordinator::CommitResult commit(
        IngestionPipeline& active_pipeline) noexcept;

    void abort() noexcept {
        if (state_ == State::Building || state_ == State::Verified) fail();
    }

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
    [[nodiscard]] const ChannelRebuildCoordinator* coordinator() const noexcept {
        return coordinator_.get();
    }
    [[nodiscard]] const LobEngine* rebuilt_engine() const noexcept {
        return shadow_engine_.get();
    }

private:
    void fail() noexcept;

    net::IGapRecoveryClient& recovery_;
    IngestionPipeline::ProfilingConfig pipeline_config_;
    PublicationChannel* publication_channel_;
    EngineConfig engine_config_;
    ChannelRebuildCoordinator::Config coordinator_config_;
    std::unique_ptr<ChannelRebuildCoordinator> coordinator_;
    std::unique_ptr<LobEngine> shadow_engine_;
    std::unique_ptr<protocol::StockDirectory> shadow_directory_;
    std::unique_ptr<IngestionPipeline> shadow_pipeline_;
    std::unique_ptr<LobEngine> adopted_engine_;
    std::unique_ptr<protocol::StockDirectory> adopted_directory_;
    State state_ = State::Idle;
    Stats stats_{};
};

}  // namespace core

#endif
