#ifndef CORE_INTERPRETATION_PUBLICATION_BRIDGE_H
#define CORE_INTERPRETATION_PUBLICATION_BRIDGE_H

#include <cstddef>
#include <cstdint>

#include "core/InterpretationExport.h"
#include "core/InterpretationReplayHistory.h"
#include "net/UnixInterpretationTransport.h"

namespace core {

struct InterpretationPublicationBridgeStats final {
    std::uint64_t events_published = 0;
    std::uint64_t event_encode_failures = 0;
    std::uint64_t event_transport_failures = 0;
    std::uint64_t events_discarded_without_client = 0;
    std::uint64_t snapshots_published = 0;
    std::uint64_t snapshot_markers_published = 0;
    std::uint64_t snapshot_failures = 0;
    std::uint64_t records_discarded_before_snapshot = 0;
    std::uint64_t client_snapshot_boundaries = 0;
};

// Connects the owner-side export gate to a transport without exposing the
// engine to a socket. The caller owns scheduling: service() is non-blocking,
// pump_events() drains the gate, and publish_snapshot() must run on the owner
// thread because snapshot export reads the authoritative engine.
class InterpretationPublicationBridge final {
public:
    struct ReplayConfig final {
        std::size_t maximum_events = 0;
        std::size_t maximum_bytes = 0;
    };

    InterpretationPublicationBridge(InterpretationExportGate& gate,
                                     net::UnixInterpretationPublisher& publisher);
    InterpretationPublicationBridge(InterpretationExportGate& gate,
                                     net::UnixInterpretationPublisher& publisher,
                                     ReplayConfig replay_config);

    InterpretationPublicationBridge(const InterpretationPublicationBridge&) = delete;
    InterpretationPublicationBridge& operator=(
        const InterpretationPublicationBridge&) = delete;

    // Services accepts/disconnects and observes client generations. A newly
    // accepted client is held behind a snapshot barrier.
    [[nodiscard]] bool service();

    // Publishes at most max_events already accepted gate records. Returns
    // false when a snapshot is required, no client exists, or transport fails.
    [[nodiscard]] bool pump_events(std::size_t max_events = 1'024);

    // Drops stale gate records, sends one coherent snapshot, consumes the
    // internal SnapshotReady marker, and resets the gate boundary. No live
    // event is published until this succeeds.
    [[nodiscard]] bool publish_snapshot(
        const LobEngine& engine,
        const protocol::StockDirectory& directory) noexcept;

    // Called by the private control plane. The request is a signal only; the
    // owner thread still performs the coherent snapshot before resuming live
    // publication.
    void request_resynchronization() noexcept;

    [[nodiscard]] bool snapshot_required() const noexcept {
        return snapshot_required_;
    }
    [[nodiscard]] bool client_connected() const noexcept {
        return publisher_.client_connected();
    }
    [[nodiscard]] const InterpretationPublicationBridgeStats& stats() const noexcept {
        return stats_;
    }
    [[nodiscard]] const interpretation::InterpretationReplayHistory& replay_history()
        const noexcept {
        return replay_history_;
    }

private:
    InterpretationExportGate& gate_;
    net::UnixInterpretationPublisher& publisher_;
    std::uint64_t seen_client_accepts_ = 0;
    bool snapshot_required_ = true;
    InterpretationPublicationBridgeStats stats_{};
    interpretation::InterpretationReplayHistory replay_history_;
};

}  // namespace core

#endif
