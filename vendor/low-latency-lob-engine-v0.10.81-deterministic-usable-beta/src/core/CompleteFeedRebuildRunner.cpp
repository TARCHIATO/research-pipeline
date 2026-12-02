#include "core/CompleteFeedRebuildRunner.h"

#include <limits>

namespace core {

CompleteFeedRebuildRunner::Result CompleteFeedRebuildRunner::run(
    IngestionPipeline& active_pipeline,
    ChannelRebuildOwner& owner,
    ICompleteFeedSource& source,
    IRebuildClock& clock) noexcept {
    if (!active_pipeline.replacement_pending() ||
        active_pipeline.pending_replacement_session().empty()) {
        return Result::NoReplacementPending;
    }
    ++stats_.attempts;

    std::unique_ptr<ICompleteFeedCursor> cursor;
    try {
        cursor = source.open(
            active_pipeline.pending_replacement_session());
    } catch (...) {
        ++stats_.source_open_failures;
        return Result::SourceOpenFailed;
    }
    if (cursor == nullptr) {
        ++stats_.source_open_failures;
        return Result::SourceOpenFailed;
    }
    if (owner.begin(
            active_pipeline, cursor->first_sequence(), clock.now_ns()) !=
        ChannelRebuildOwner::BeginResult::Started) {
        ++stats_.begin_failures;
        return Result::BeginRejected;
    }

    for (;;) {
        CompleteFeedPacket packet{};
        const auto read_result = cursor->read(packet);
        const auto now_ns = clock.now_ns();
        if (read_result == CompleteFeedReadResult::Failed) {
            owner.abort();
            ++stats_.source_read_failures;
            return Result::SourceReadFailed;
        }
        if (read_result == CompleteFeedReadResult::Complete) {
            if (owner.finish(
                    cursor->advertised_next_sequence(), now_ns) !=
                ChannelRebuildOwner::FinishResult::Verified) {
                ++stats_.verification_failures;
                return Result::VerificationRejected;
            }
            if (owner.commit(active_pipeline) !=
                ChannelRebuildCoordinator::CommitResult::Committed) {
                ++stats_.commit_failures;
                return Result::CommitRejected;
            }
            ++stats_.commits;
            return Result::Committed;
        }
        if (packet.mold_payload.size() >
                std::numeric_limits<std::uint32_t>::max() ||
            owner.ingest_packet(
                packet.mold_payload.data(),
                static_cast<std::uint32_t>(packet.mold_payload.size()),
                now_ns, packet.capture_timestamp) !=
                ChannelRebuildOwner::IngestResult::Accepted) {
            owner.abort();
            ++stats_.packet_rejections;
            return Result::PacketRejected;
        }
        ++stats_.packets_forwarded;
    }
}

}  // namespace core
