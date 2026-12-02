#include "core/InterpretationPublicationBridge.h"

#include <optional>
#include <vector>

#include "core/InterpretationProtocol.h"

namespace core {
namespace {

class TransportSnapshotWriter final : public InterpretationSnapshotWriter {
public:
    explicit TransportSnapshotWriter(
        net::UnixInterpretationPublisher& publisher) noexcept
        : publisher_(publisher) {}

    bool begin(const InterpretationSnapshotHeader& header) noexcept override {
        header_ = header;
        try {
            const auto encoded =
                interpretation::ProtocolCodec::encode_snapshot_header(header);
            return encoded && publisher_.publish(*encoded);
        } catch (...) {
            return false;
        }
    }

    bool write_instrument(const InterpretationInstrument& instrument) noexcept override {
        try {
            const auto encoded = interpretation::ProtocolCodec::encode_snapshot_instrument(
                instrument);
            return encoded && publisher_.publish(*encoded);
        } catch (...) {
            return false;
        }
    }

    bool write_order(const InterpretationOrder& order) noexcept override {
        try {
            const auto encoded =
                interpretation::ProtocolCodec::encode_snapshot_order(order);
            return encoded && publisher_.publish(*encoded);
        } catch (...) {
            return false;
        }
    }

    bool end() noexcept override {
        try {
            return publisher_.publish(
                interpretation::ProtocolCodec::encode_snapshot_end());
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] const InterpretationSnapshotHeader& header() const noexcept {
        return header_;
    }

private:
    net::UnixInterpretationPublisher& publisher_;
    InterpretationSnapshotHeader header_{};
};

bool is_snapshot_ready(const InterpretationEvent& event) noexcept {
    return event.record_type == static_cast<std::uint8_t>(InterpretationRecordType::Control) &&
           event.control_kind == static_cast<std::uint8_t>(InterpretationControlKind::SnapshotReady);
}

}  // namespace

InterpretationPublicationBridge::InterpretationPublicationBridge(
    InterpretationExportGate& gate,
    net::UnixInterpretationPublisher& publisher)
    : InterpretationPublicationBridge(gate, publisher, ReplayConfig{0, 0}) {}

InterpretationPublicationBridge::InterpretationPublicationBridge(
    InterpretationExportGate& gate,
    net::UnixInterpretationPublisher& publisher, ReplayConfig replay_config)
    : gate_(gate), publisher_(publisher),
      seen_client_accepts_(publisher.stats().clients_accepted),
      replay_history_({replay_config.maximum_events,
                       replay_config.maximum_bytes}) {}

bool InterpretationPublicationBridge::service() {
    const bool was_connected = publisher_.client_connected();
    if (!publisher_.service()) return false;
    const auto accepted = publisher_.stats().clients_accepted;
    if (accepted != seen_client_accepts_) {
        seen_client_accepts_ = accepted;
        snapshot_required_ = true;
        ++stats_.client_snapshot_boundaries;
    }
    if (was_connected && !publisher_.client_connected()) snapshot_required_ = true;
    return true;
}

bool InterpretationPublicationBridge::pump_events(std::size_t max_events) {
    if (max_events == 0) {
        return false;
    }
    const bool client_connected = publisher_.client_connected();
    if (client_connected && snapshot_required_) return false;
    std::size_t pumped = 0;
    InterpretationEvent event{};
    while (pumped < max_events && gate_.try_consume(event)) {
        ++pumped;
        if (is_snapshot_ready(event)) {
            replay_history_.reset_after_snapshot(event.kinetic_sequence);
            snapshot_required_ = true;
            ++stats_.client_snapshot_boundaries;
            return false;
        }
        std::optional<std::vector<std::uint8_t>> encoded;
        try {
            encoded = interpretation::ProtocolCodec::encode_event(event);
        } catch (...) {
            ++stats_.event_encode_failures;
            snapshot_required_ = true;
            return false;
        }
        if (!encoded) {
            ++stats_.event_encode_failures;
            snapshot_required_ = true;
            return false;
        }
        if (replay_history_.enabled()) (void)replay_history_.append(event);
        if (!client_connected) {
            ++stats_.events_discarded_without_client;
            continue;
        }
        if (!publisher_.publish(*encoded)) {
            ++stats_.event_transport_failures;
            snapshot_required_ = true;
            return false;
        }
        ++stats_.events_published;
    }
    return true;
}

bool InterpretationPublicationBridge::publish_snapshot(
    const LobEngine& engine,
    const protocol::StockDirectory& directory) noexcept {
    if (!publisher_.client_connected()) return false;

    // Any records produced before this client was accepted belong to an old
    // publication generation. The authoritative snapshot supersedes them.
    InterpretationEvent stale{};
    while (gate_.try_consume(stale)) ++stats_.records_discarded_before_snapshot;

    TransportSnapshotWriter writer(publisher_);
    if (!gate_.export_snapshot(engine, directory, writer)) {
        ++stats_.snapshot_failures;
        snapshot_required_ = true;
        return false;
    }

    bool marker_seen = false;
    InterpretationEvent marker{};
    while (gate_.try_consume(marker)) {
        if (is_snapshot_ready(marker)) {
            try {
                const auto encoded = interpretation::ProtocolCodec::encode_event(marker);
                if (!encoded || !publisher_.publish(*encoded)) {
                    ++stats_.snapshot_failures;
                    snapshot_required_ = true;
                    return false;
                }
            } catch (...) {
                ++stats_.snapshot_failures;
                snapshot_required_ = true;
                return false;
            }
            ++stats_.snapshot_markers_published;
            marker_seen = true;
            break;
        }
        ++stats_.records_discarded_before_snapshot;
    }
    if (!marker_seen || !gate_.reset_after_snapshot(writer.header())) {
        ++stats_.snapshot_failures;
        snapshot_required_ = true;
        return false;
    }
    replay_history_.reset_after_snapshot(writer.header().last_kinetic_sequence);
    snapshot_required_ = false;
    ++stats_.snapshots_published;
    return true;
}

void InterpretationPublicationBridge::request_resynchronization() noexcept {
    gate_.request_resynchronization();
    snapshot_required_ = true;
}

}  // namespace core
