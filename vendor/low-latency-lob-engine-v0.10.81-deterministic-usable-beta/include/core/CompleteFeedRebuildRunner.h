#ifndef CORE_COMPLETE_FEED_REBUILD_RUNNER_H
#define CORE_COMPLETE_FEED_REBUILD_RUNNER_H

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/ChannelRebuildOwner.h"

namespace core {

struct CompleteFeedPacket final {
    // The cursor owns this storage until the next read() call.
    std::span<const std::uint8_t> mold_payload;
    std::optional<lob::domain::CaptureTimestamp> capture_timestamp;
};

enum class CompleteFeedReadResult : std::uint8_t {
    Packet,
    Complete,
    Failed,
};

class ICompleteFeedCursor {
public:
    virtual ~ICompleteFeedCursor() = default;
    [[nodiscard]] virtual std::uint64_t first_sequence() const noexcept = 0;
    // Implementations must apply their own bounded I/O timeout. Coordinator
    // elapsed-time enforcement is checked immediately after every return.
    [[nodiscard]] virtual CompleteFeedReadResult read(
        CompleteFeedPacket& packet) noexcept = 0;
    [[nodiscard]] virtual std::uint64_t advertised_next_sequence()
        const noexcept = 0;
    [[nodiscard]] virtual std::string_view error() const noexcept = 0;
};

class ICompleteFeedSource {
public:
    virtual ~ICompleteFeedSource() = default;
    [[nodiscard]] virtual std::unique_ptr<ICompleteFeedCursor> open(
        std::string_view replacement_session) = 0;
};

class IRebuildClock {
public:
    virtual ~IRebuildClock() = default;
    [[nodiscard]] virtual std::uint64_t now_ns() noexcept = 0;
};

class CompleteFeedRebuildRunner final {
public:
    enum class Result : std::uint8_t {
        Committed,
        NoReplacementPending,
        SourceOpenFailed,
        BeginRejected,
        SourceReadFailed,
        PacketRejected,
        VerificationRejected,
        CommitRejected,
    };

    struct Stats final {
        std::uint64_t attempts = 0;
        std::uint64_t source_open_failures = 0;
        std::uint64_t begin_failures = 0;
        std::uint64_t source_read_failures = 0;
        std::uint64_t packets_forwarded = 0;
        std::uint64_t packet_rejections = 0;
        std::uint64_t verification_failures = 0;
        std::uint64_t commit_failures = 0;
        std::uint64_t commits = 0;
    };

    [[nodiscard]] Result run(
        IngestionPipeline& active_pipeline,
        ChannelRebuildOwner& owner,
        ICompleteFeedSource& source,
        IRebuildClock& clock) noexcept;

    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

private:
    Stats stats_{};
};

}  // namespace core

#endif
