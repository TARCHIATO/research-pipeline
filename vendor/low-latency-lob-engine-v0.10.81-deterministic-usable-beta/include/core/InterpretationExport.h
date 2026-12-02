#ifndef CORE_INTERPRETATION_EXPORT_H
#define CORE_INTERPRETATION_EXPORT_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>

#include "core/LobEngine.h"
#include "core/StateDigest.h"
#include "lob/domain/NormalizedEvent.h"
#include "lob/domain/Result.h"
#include "protocol/StockDirectory.h"

namespace core {

enum class InterpretationRecordType : std::uint8_t {
    NormalizedEvent,
    Quality,
    Control,
};

enum class InterpretationControlKind : std::uint8_t {
    GapDetected,
    GapRecovered,
    SessionReplacement,
    Quarantined,
    ExportOverflow,
    ResyncRequired,
    SnapshotReady,
};

// This is a semantic value record, not a view into the engine. The complete
// normalized event is copied for the in-process contract. A future
// inter-process transport must serialize it through a versioned codec rather
// than exposing this representation directly.
struct InterpretationEvent final {
    std::uint32_t schema_version = 2;
    std::uint64_t kinetic_sequence = 0;
    std::uint64_t journal_sequence = 0;
    std::uint64_t producer_timestamp_ns = 0;
    std::uint8_t record_type =
        static_cast<std::uint8_t>(InterpretationRecordType::NormalizedEvent);
    std::uint8_t transition_status = 0;
    std::uint16_t error_code = 0;
    std::uint8_t validity_before = 0;
    std::uint8_t validity_after = 0;
    std::uint8_t commit_succeeded = 0;
    std::uint8_t control_kind = 0;
    std::uint16_t reserved = 0;

    lob::domain::FeedId feed_id;
    lob::domain::ChannelId channel_id;
    lob::domain::SessionId session_id;
    lob::domain::TradingDay trading_day;

    std::uint64_t feed_sequence = 0;
    std::uint64_t exchange_timestamp = 0;
    std::uint64_t capture_timestamp = 0;
    std::uint64_t receive_timestamp = 0;

    std::uint32_t instrument_id = 0;
    std::uint32_t venue_instrument_id = 0;
    std::uint64_t order_id = 0;
    std::uint64_t secondary_id = 0;

    std::int64_t price_ticks = 0;
    std::uint8_t price_scale = 0;
    std::uint64_t quantity = 0;
    std::int64_t quantity_delta = 0;

    std::uint8_t event_type = 0;
    std::uint8_t side = 0;
    std::uint8_t validity = 0;
    std::uint32_t flags = 0;

    lob::domain::NormalizedEvent normalized_event{};
};

static_assert(std::is_trivially_copyable_v<InterpretationEvent>);

enum class InterpretationEventFlag : std::uint32_t {
    HasInstrument = 1u << 0,
    HasVenueInstrument = 1u << 1,
    HasOrder = 1u << 2,
    HasSecondary = 1u << 3,
    HasPrice = 1u << 4,
    HasQuantity = 1u << 5,
    HasQuantityDelta = 1u << 6,
    HasCaptureTimestamp = 1u << 7,
    HasReceiveTimestamp = 1u << 8,
    Recovered = 1u << 9,
    PriceFromRestingOrder = 1u << 10,
    HasJournalSequence = 1u << 11,
    HasNormalizedEvent = 1u << 12,
    HasTransitionResult = 1u << 13,
    QualityRecord = 1u << 14,
    ControlRecord = 1u << 15,
    HasPriceScale = 1u << 16,
    // ExportOverflow is always a hard resynchronization boundary. This flag
    // makes that obligation explicit on the control record itself.
    ResyncRequired = 1u << 17,
};

constexpr std::uint32_t operator|(InterpretationEventFlag left,
                                   InterpretationEventFlag right) noexcept {
    return static_cast<std::uint32_t>(left) |
           static_cast<std::uint32_t>(right);
}

struct InterpretationSnapshotHeader final {
    static constexpr std::uint32_t current_schema_version = 2;

    std::uint32_t schema_version = current_schema_version;
    lob::domain::SourceIdentity source;
    lob::domain::FeedSequence last_feed_sequence;
    // Export-stream boundary used by an external consumer to resume exactly
    // after this snapshot. It is independent from the feed sequence.
    std::uint64_t last_kinetic_sequence = 0;
    std::uint64_t journal_sequence = 0;
    bool has_journal_sequence = false;
    lob::domain::StateValidity validity = lob::domain::StateValidity::Initializing;
    StateDigest state_digest{};
    std::uint32_t instrument_count = 0;
    std::uint64_t active_order_count = 0;
};

struct InterpretationInstrument final {
    std::uint32_t instrument_id = 0;
    std::uint32_t venue_instrument_id = 0;
    std::uint8_t price_scale = 0;
    std::uint64_t round_lot_size = 0;
    std::array<char, 16> symbol{};
    char trading_state = 0;
    std::uint32_t last_trade_price_ticks = 0;
    std::uint64_t cumulative_volume = 0;
};

struct InterpretationOrder final {
    std::uint32_t instrument_id = 0;
    std::uint64_t venue_instrument_id = 0;
    std::uint64_t order_id = 0;
    std::int64_t price_ticks = 0;
    std::uint64_t quantity = 0;
    std::uint64_t time_priority = 0;
    std::uint8_t side = 0;
    std::array<char, 8> participant{};
};

static_assert(std::is_trivially_copyable_v<InterpretationSnapshotHeader>);
static_assert(std::is_trivially_copyable_v<InterpretationInstrument>);
static_assert(std::is_trivially_copyable_v<InterpretationOrder>);

// A consumer may allocate and serialize in its own implementation. The
// engine invokes this writer only from the owner thread, after checking the
// complete state. Returning false aborts the snapshot; no partial snapshot is
// reported as successful.
class InterpretationSnapshotWriter {
public:
    virtual ~InterpretationSnapshotWriter() = default;

    [[nodiscard]] virtual bool begin(
        const InterpretationSnapshotHeader& header) noexcept = 0;
    [[nodiscard]] virtual bool write_instrument(
        const InterpretationInstrument& instrument) noexcept = 0;
    [[nodiscard]] virtual bool write_order(
        const InterpretationOrder& order) noexcept = 0;
    [[nodiscard]] virtual bool end() noexcept = 0;

    virtual void abort() noexcept {}
};

enum class InterpretationResyncReason : std::uint8_t {
    None,
    ExportOverflow,
    SourceGap,
    SessionReplacement,
    Quarantined,
};

struct InterpretationExportStatus final {
    bool enabled = false;
    bool compromised = false;
    bool resync_required = false;
    std::uint64_t events_exported = 0;
    std::uint64_t overflow_count = 0;
    std::uint64_t gaps_observed = 0;
    std::uint64_t resync_requests = 0;
    std::size_t occupancy = 0;
    std::uint64_t last_feed_sequence = 0;
    std::uint64_t last_kinetic_sequence = 0;
    std::uint64_t last_journal_sequence = 0;
    std::uint64_t last_consumer_latency_ns = 0;
    std::uint64_t snapshot_feed_sequence = 0;
    InterpretationResyncReason resync_reason = InterpretationResyncReason::None;
};

class InterpretationExportGate final {
public:
    struct Config final {
        bool enabled = false;
        std::size_t capacity = 65'536;
        std::uint32_t schema_version =
            InterpretationSnapshotHeader::current_schema_version;
        bool publish_normalized_events = false;
        bool publish_snapshots = false;
        // The option is retained in the explicit configuration contract. A
        // gate always fails closed on overflow; accepting false would violate
        // the consumer synchronization protocol.
        bool fail_closed_on_overflow = true;
        bool publish_quality_records = false;
        bool publish_control_records = false;
    };

    InterpretationExportGate();
    explicit InterpretationExportGate(Config config);
    ~InterpretationExportGate();
    InterpretationExportGate(const InterpretationExportGate&) = delete;
    InterpretationExportGate& operator=(const InterpretationExportGate&) = delete;

    [[nodiscard]] bool enabled() const noexcept { return config_.enabled; }
    [[nodiscard]] bool publish_normalized_events() const noexcept {
        return config_.publish_normalized_events;
    }
    [[nodiscard]] bool publish_snapshots() const noexcept {
        return config_.publish_snapshots;
    }
    [[nodiscard]] std::uint32_t schema_version() const noexcept {
        return config_.schema_version;
    }

    // Helper for callers that only have an engine-applied transition. This
    // path deliberately does not claim durable commit: only the ingestion
    // pipeline, which owns the committer result, may set commit_succeeded.
    // The optional pre-transition order view preserves fields absent from ITCH
    // execution/cancel/delete messages without exposing an Order pointer.
    [[nodiscard]] bool publish_applied(
        const lob::domain::NormalizedEvent& event,
        lob::domain::StateValidity validity,
        const std::optional<LobEngine::OrderView>& previous_order = std::nullopt,
        bool recovered = false) noexcept;

    // Full transition contract used by the ingestion pipeline. The caller
    // must provide the actual durable-commit result; this is not inferred
    // from the transition status.
    [[nodiscard]] bool publish_transition(
        const lob::domain::NormalizedEvent& event,
        const lob::domain::TransitionResult& transition,
        bool commit_succeeded,
        std::optional<std::uint64_t> journal_sequence = std::nullopt,
        const std::optional<LobEngine::OrderView>& previous_order = std::nullopt,
        bool recovered = false) noexcept;

    // Decoder failures have no NormalizedEvent, but remain in the source
    // quality stream instead of becoming silent omissions.
    [[nodiscard]] bool publish_processing_error(
        const lob::domain::ProcessingError& error,
        const lob::domain::TransitionResult& transition) noexcept;

    [[nodiscard]] bool publish_control(
        InterpretationControlKind kind,
        const lob::domain::SourceContext& context,
        lob::domain::StateValidity validity_before,
        lob::domain::StateValidity validity_after,
        lob::domain::ErrorCode reason = lob::domain::ErrorCode::None) noexcept;

    // Emits SnapshotReady(B) after the owner-thread writer has completed a
    // coherent snapshot at B. Consumers can use this marker to switch from
    // the drained pre-snapshot ring to replay beginning at B + 1.
    [[nodiscard]] bool publish_snapshot_ready(
        const InterpretationSnapshotHeader& header) noexcept;

    // These are owner-side source-health notifications. A recovered gap is
    // cleared only when no overflow or other sticky compromise remains.
    void note_gap_detected() noexcept;
    void note_gap_recovered() noexcept;
    void note_session_replacement() noexcept;
    void note_quarantined() noexcept;

    [[nodiscard]] bool try_consume(InterpretationEvent& event) noexcept;
    [[nodiscard]] std::size_t size_approx() const noexcept;

    // Consumer-side request marker. It is intentionally only a signal; the
    // owner must create a snapshot and explicitly reset the channel boundary.
    void request_resynchronization() noexcept;
    [[nodiscard]] bool reset_after_snapshot(
        const InterpretationSnapshotHeader& snapshot) noexcept;

    [[nodiscard]] InterpretationExportStatus status() const noexcept;

    // Owner-thread-only API. It never reads a live structure from a consumer
    // thread and returns false for an invalid or incoherent state.
    [[nodiscard]] bool export_snapshot(
        const LobEngine& engine, const protocol::StockDirectory& directory,
        InterpretationSnapshotWriter& writer) noexcept;

private:
    struct Channel;

    Config config_;
    std::unique_ptr<Channel> channel_;
    std::optional<lob::domain::SourceContext> cursor_;

    std::atomic<std::uint64_t> events_exported_{0};
    std::atomic<std::uint64_t> overflow_count_{0};
    std::atomic<std::uint64_t> gaps_observed_{0};
    std::atomic<std::uint64_t> resync_requests_{0};
    std::atomic<std::uint64_t> last_feed_sequence_{0};
    std::atomic<std::uint64_t> last_kinetic_sequence_{0};
    std::atomic<std::uint64_t> last_journal_sequence_{0};
    std::atomic<std::uint64_t> last_consumer_latency_ns_{0};
    std::atomic<std::uint64_t> snapshot_feed_sequence_{0};
    std::atomic<bool> compromised_{false};
    std::atomic<bool> resync_required_{false};
    std::atomic<InterpretationResyncReason> resync_reason{
        InterpretationResyncReason::None};
    std::uint64_t next_kinetic_sequence_ = 0;
    InterpretationEvent emergency_record_{};
    // 0 = empty, 1 = producer owns the cell, 2 = consumer may read it.
    std::atomic<std::uint8_t> emergency_record_state_{0};

    [[nodiscard]] bool publish_record(InterpretationEvent& record,
                                      bool publication_enabled) noexcept;
    [[nodiscard]] bool publish_emergency_record(
        const InterpretationEvent& record) noexcept;
};

}  // namespace core

#endif
