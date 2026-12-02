#include "core/InterpretationExport.h"

#include <chrono>
#include <cstring>
#include <limits>

namespace core {
namespace {

constexpr std::uint32_t bit(InterpretationEventFlag flag) noexcept {
    return static_cast<std::uint32_t>(flag);
}

void add_flag(InterpretationEvent& event, InterpretationEventFlag flag) noexcept {
    event.flags |= bit(flag);
}

void set_side(InterpretationEvent& event, lob::domain::Side side) noexcept {
    event.side = side == lob::domain::Side::Buy ? 1 : 2;
}

void set_instrument(InterpretationEvent& event,
                    lob::domain::InstrumentId instrument) noexcept {
    event.instrument_id = instrument.value();
    add_flag(event, InterpretationEventFlag::HasInstrument);
}

void set_venue(InterpretationEvent& event,
               lob::domain::VenueInstrumentId instrument) noexcept {
    event.venue_instrument_id = instrument.value();
    add_flag(event, InterpretationEventFlag::HasVenueInstrument);
}

void set_order(InterpretationEvent& event, std::uint64_t order_id) noexcept {
    event.order_id = order_id;
    add_flag(event, InterpretationEventFlag::HasOrder);
}

void set_price(InterpretationEvent& event, lob::domain::Price price) noexcept {
    event.price_ticks = price.mantissa();
    event.price_scale = price.scale();
    add_flag(event, InterpretationEventFlag::HasPrice);
    add_flag(event, InterpretationEventFlag::HasPriceScale);
}

void set_quantity(InterpretationEvent& event, std::uint64_t quantity) noexcept {
    event.quantity = quantity;
    add_flag(event, InterpretationEventFlag::HasQuantity);
}

void set_delta(InterpretationEvent& event, std::int64_t delta) noexcept {
    event.quantity_delta = delta;
    add_flag(event, InterpretationEventFlag::HasQuantityDelta);
}

std::optional<std::int64_t> signed_quantity(std::uint64_t quantity,
                                            bool negative) noexcept {
    if (quantity > static_cast<std::uint64_t>(
                       std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
    }
    const auto value = static_cast<std::int64_t>(quantity);
    return negative ? -value : value;
}

std::optional<std::int64_t> quantity_difference(std::uint64_t after,
                                                std::uint64_t before) noexcept {
    constexpr auto maximum = static_cast<std::uint64_t>(
        std::numeric_limits<std::int64_t>::max());
    if (after > maximum || before > maximum) return std::nullopt;
    if (after >= before) {
        const auto difference = after - before;
        return difference <= maximum
            ? std::optional<std::int64_t>{static_cast<std::int64_t>(difference)}
            : std::nullopt;
    }
    const auto difference = before - after;
    return difference <= maximum
        ? std::optional<std::int64_t>{-static_cast<std::int64_t>(difference)}
        : std::nullopt;
}

std::uint8_t event_side(lob::domain::Side side) noexcept {
    return side == lob::domain::Side::Buy ? 1 : 2;
}

}  // namespace

struct InterpretationExportGate::Channel final {
    explicit Channel(std::size_t requested_capacity)
        : capacity(requested_capacity), mask(requested_capacity - 1),
          buffer(std::make_unique<InterpretationEvent[]>(requested_capacity)) {}

    [[nodiscard]] bool try_push(const InterpretationEvent& event) noexcept {
        const std::size_t head_value = head.load(std::memory_order_relaxed);
        const std::size_t tail_value = tail.load(std::memory_order_acquire);
        if (head_value - tail_value >= capacity) return false;
        buffer[head_value & mask] = event;
        head.store(head_value + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool try_pop(InterpretationEvent& event) noexcept {
        const std::size_t tail_value = tail.load(std::memory_order_relaxed);
        if (tail_value == head.load(std::memory_order_acquire)) return false;
        event = buffer[tail_value & mask];
        tail.store(tail_value + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t head_value = head.load(std::memory_order_acquire);
        const std::size_t tail_value = tail.load(std::memory_order_acquire);
        return head_value - tail_value;
    }

    const std::size_t capacity;
    const std::size_t mask;
    std::unique_ptr<InterpretationEvent[]> buffer;
    alignas(64) std::atomic<std::size_t> head{0};
    alignas(64) std::atomic<std::size_t> tail{0};
};

InterpretationExportGate::InterpretationExportGate(Config config)
    : config_(config) {
    if (config_.schema_version !=
        InterpretationSnapshotHeader::current_schema_version) {
        throw std::invalid_argument("unsupported interpretation export schema");
    }
    if (!config_.enabled) return;
    if (!config_.fail_closed_on_overflow || config_.capacity < 2 ||
        (config_.capacity & (config_.capacity - 1)) != 0) {
        throw std::invalid_argument(
            "interpretation export requires fail-closed power-of-two capacity");
    }
    channel_ = std::make_unique<Channel>(config_.capacity);
}

InterpretationExportGate::InterpretationExportGate()
    : InterpretationExportGate(Config{}) {}

InterpretationExportGate::~InterpretationExportGate() = default;

bool InterpretationExportGate::publish_applied(
    const lob::domain::NormalizedEvent& event,
    lob::domain::StateValidity validity,
    const std::optional<LobEngine::OrderView>& previous_order,
    bool recovered) noexcept {
    return publish_transition(
        event, lob::domain::TransitionResult::applied(validity), false,
        std::nullopt, previous_order, recovered);
}

bool InterpretationExportGate::publish_transition(
    const lob::domain::NormalizedEvent& event,
    const lob::domain::TransitionResult& transition,
    bool commit_succeeded,
    std::optional<std::uint64_t> journal_sequence,
    const std::optional<LobEngine::OrderView>& previous_order,
    bool recovered) noexcept {
    if (!config_.enabled) return true;

    InterpretationEvent output{};
    output.schema_version = config_.schema_version;
    output.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::NormalizedEvent);
    output.transition_status = static_cast<std::uint8_t>(transition.status());
    output.error_code = static_cast<std::uint16_t>(transition.error());
    output.validity_before = static_cast<std::uint8_t>(
        transition.validity_before());
    output.validity_after = static_cast<std::uint8_t>(
        transition.validity_after());
    output.commit_succeeded = commit_succeeded ? 1 : 0;
    output.feed_id = event.context.source.feed_id;
    output.channel_id = event.context.source.channel_id;
    output.session_id = event.context.source.session_id;
    output.trading_day = event.context.source.trading_day;
    output.feed_sequence = event.context.feed_sequence.value();
    output.exchange_timestamp = event.context.exchange_timestamp.value();
    output.validity = static_cast<std::uint8_t>(transition.validity_after());
    output.event_type = static_cast<std::uint8_t>(event.kind());
    output.normalized_event = event;
    add_flag(output, InterpretationEventFlag::HasNormalizedEvent);
    add_flag(output, InterpretationEventFlag::HasTransitionResult);
    if (journal_sequence) {
        output.journal_sequence = *journal_sequence;
        add_flag(output, InterpretationEventFlag::HasJournalSequence);
        last_journal_sequence_.store(*journal_sequence,
                                     std::memory_order_release);
    }
    if (event.context.capture_timestamp) {
        output.capture_timestamp = event.context.capture_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasCaptureTimestamp);
    }
    if (event.context.receive_timestamp) {
        output.receive_timestamp = event.context.receive_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasReceiveTimestamp);
    }
    if (event.context.venue_instrument_id) {
        set_venue(output, *event.context.venue_instrument_id);
    }
    if (recovered) add_flag(output, InterpretationEventFlag::Recovered);

    std::visit([&](const auto& payload) noexcept {
        using Payload = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<Payload, lob::domain::InstrumentDirectoryEvent>) {
            set_instrument(output, payload.instrument_id);
            set_venue(output, payload.venue_instrument_id);
        } else if constexpr (std::is_same_v<Payload, lob::domain::TradingStatusEvent>) {
            set_instrument(output, payload.instrument_id);
        } else if constexpr (std::is_same_v<Payload, lob::domain::AddOrderEvent>) {
            set_instrument(output, payload.instrument_id);
            set_order(output, payload.order_id.value());
            set_side(output, payload.side);
            set_quantity(output, payload.quantity.value());
            if (const auto delta = signed_quantity(payload.quantity.value(), false))
                set_delta(output, *delta);
            set_price(output, payload.price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::ExecuteOrderEvent>) {
            set_order(output, payload.order_id.value());
            output.secondary_id = payload.match_id.value();
            add_flag(output, InterpretationEventFlag::HasSecondary);
            set_quantity(output, payload.quantity.value());
            if (const auto delta = signed_quantity(payload.quantity.value(), true))
                set_delta(output, *delta);
            if (payload.execution_price) {
                set_price(output, *payload.execution_price);
            } else if (previous_order) {
                output.instrument_id = previous_order->stock_id;
                add_flag(output, InterpretationEventFlag::HasInstrument);
                output.side = event_side(previous_order->side == 'B'
                    ? lob::domain::Side::Buy : lob::domain::Side::Sell);
                const auto resting_price = lob::domain::Price::from(
                    previous_order->price, previous_order->price_scale);
                if (resting_price) set_price(output, *resting_price);
                add_flag(output, InterpretationEventFlag::PriceFromRestingOrder);
            }
        } else if constexpr (std::is_same_v<Payload, lob::domain::CancelOrderEvent>) {
            set_order(output, payload.order_id.value());
            set_quantity(output, payload.quantity.value());
            if (const auto delta = signed_quantity(payload.quantity.value(), true))
                set_delta(output, *delta);
            if (previous_order) {
                output.instrument_id = previous_order->stock_id;
                output.side = event_side(previous_order->side == 'B'
                    ? lob::domain::Side::Buy : lob::domain::Side::Sell);
                add_flag(output, InterpretationEventFlag::HasInstrument);
            }
        } else if constexpr (std::is_same_v<Payload, lob::domain::DeleteOrderEvent>) {
            set_order(output, payload.order_id.value());
            if (previous_order) {
                output.instrument_id = previous_order->stock_id;
                output.side = event_side(previous_order->side == 'B'
                    ? lob::domain::Side::Buy : lob::domain::Side::Sell);
                add_flag(output, InterpretationEventFlag::HasInstrument);
                set_quantity(output, previous_order->shares);
                if (const auto delta = signed_quantity(previous_order->shares, true))
                    set_delta(output, *delta);
                const auto resting_price = lob::domain::Price::from(
                    previous_order->price, previous_order->price_scale);
                if (resting_price) set_price(output, *resting_price);
                add_flag(output, InterpretationEventFlag::PriceFromRestingOrder);
            }
        } else if constexpr (std::is_same_v<Payload, lob::domain::ReplaceOrderEvent>) {
            set_order(output, payload.original_order_id.value());
            output.secondary_id = payload.new_order_id.value();
            add_flag(output, InterpretationEventFlag::HasSecondary);
            set_quantity(output, payload.quantity.value());
            set_price(output, payload.price);
            if (previous_order) {
                output.instrument_id = previous_order->stock_id;
                output.side = event_side(previous_order->side == 'B'
                    ? lob::domain::Side::Buy : lob::domain::Side::Sell);
                add_flag(output, InterpretationEventFlag::HasInstrument);
                if (const auto delta = quantity_difference(
                        payload.quantity.value(), previous_order->shares))
                    set_delta(output, *delta);
            }
        } else if constexpr (std::is_same_v<Payload, lob::domain::TradeEvent>) {
            set_instrument(output, payload.instrument_id);
            if (payload.order_id) set_order(output, payload.order_id->value());
            set_side(output, payload.side);
            output.secondary_id = payload.match_id.value();
            add_flag(output, InterpretationEventFlag::HasSecondary);
            set_quantity(output, payload.quantity.value());
            set_price(output, payload.price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::CrossTradeEvent>) {
            set_instrument(output, payload.instrument_id);
            output.secondary_id = payload.match_id.value();
            add_flag(output, InterpretationEventFlag::HasSecondary);
            set_quantity(output, payload.quantity.value());
            set_price(output, payload.price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::BrokenTradeEvent>) {
            output.secondary_id = payload.match_id.value();
            add_flag(output, InterpretationEventFlag::HasSecondary);
        } else if constexpr (std::is_same_v<Payload, lob::domain::ImbalanceEvent>) {
            set_instrument(output, payload.instrument_id);
            set_quantity(output, payload.imbalance_quantity.value());
        } else if constexpr (std::is_same_v<Payload, lob::domain::ReferencePriceEvent>) {
            set_instrument(output, payload.instrument_id);
            set_price(output, payload.price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::RegulatoryStatusEvent>) {
            if (payload.instrument_id) set_instrument(output, *payload.instrument_id);
        } else if constexpr (std::is_same_v<Payload, lob::domain::MarketParticipantPositionEvent>) {
            set_instrument(output, payload.instrument_id);
        } else if constexpr (std::is_same_v<Payload, lob::domain::IpoQuotingPeriodEvent>) {
            set_instrument(output, payload.instrument_id);
            set_price(output, payload.ipo_price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::AuctionCollarEvent>) {
            set_instrument(output, payload.instrument_id);
            set_price(output, payload.reference_price);
        } else if constexpr (std::is_same_v<Payload, lob::domain::OperationalHaltEvent>) {
            set_instrument(output, payload.instrument_id);
        } else if constexpr (std::is_same_v<Payload, lob::domain::DirectListingPriceDiscoveryEvent>) {
            set_instrument(output, payload.instrument_id);
            set_price(output, payload.near_execution_price);
        }
    }, event.payload);

    cursor_ = event.context;
    last_feed_sequence_.store(output.feed_sequence, std::memory_order_release);
    return publish_record(output, config_.publish_normalized_events);
}

bool InterpretationExportGate::publish_processing_error(
    const lob::domain::ProcessingError& error,
    const lob::domain::TransitionResult& transition) noexcept {
    if (!config_.enabled) return true;

    InterpretationEvent output{};
    output.schema_version = config_.schema_version;
    output.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    output.transition_status = static_cast<std::uint8_t>(transition.status());
    output.error_code = static_cast<std::uint16_t>(error.code);
    output.validity_before = static_cast<std::uint8_t>(
        transition.validity_before());
    output.validity_after = static_cast<std::uint8_t>(
        transition.validity_after());
    output.validity = output.validity_after;
    output.commit_succeeded = 0;
    output.feed_id = error.context.source.feed_id;
    output.channel_id = error.context.source.channel_id;
    output.session_id = error.context.source.session_id;
    output.trading_day = error.context.source.trading_day;
    output.feed_sequence = error.context.feed_sequence.value();
    output.exchange_timestamp = error.context.exchange_timestamp.value();
    output.event_type = 0xff;
    if (error.context.capture_timestamp) {
        output.capture_timestamp = error.context.capture_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasCaptureTimestamp);
    }
    if (error.context.receive_timestamp) {
        output.receive_timestamp = error.context.receive_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasReceiveTimestamp);
    }
    if (error.context.venue_instrument_id) {
        set_venue(output, *error.context.venue_instrument_id);
    }
    if (error.instrument_id) set_instrument(output, *error.instrument_id);
    if (error.order_id) set_order(output, error.order_id->value());
    add_flag(output, InterpretationEventFlag::HasTransitionResult);
    add_flag(output, InterpretationEventFlag::QualityRecord);
    cursor_ = error.context;
    last_feed_sequence_.store(output.feed_sequence, std::memory_order_release);
    return publish_record(output, config_.publish_quality_records);
}

bool InterpretationExportGate::publish_control(
    InterpretationControlKind kind,
    const lob::domain::SourceContext& context,
    lob::domain::StateValidity validity_before,
    lob::domain::StateValidity validity_after,
    lob::domain::ErrorCode reason) noexcept {
    if (!config_.enabled) return true;

    InterpretationEvent output{};
    output.schema_version = config_.schema_version;
    output.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Control);
    output.control_kind = static_cast<std::uint8_t>(kind);
    output.error_code = static_cast<std::uint16_t>(reason);
    output.validity_before = static_cast<std::uint8_t>(validity_before);
    output.validity_after = static_cast<std::uint8_t>(validity_after);
    output.validity = output.validity_after;
    output.feed_id = context.source.feed_id;
    output.channel_id = context.source.channel_id;
    output.session_id = context.source.session_id;
    output.trading_day = context.source.trading_day;
    output.feed_sequence = context.feed_sequence.value();
    output.exchange_timestamp = context.exchange_timestamp.value();
    output.event_type = 0xfe;
    if (context.capture_timestamp) {
        output.capture_timestamp = context.capture_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasCaptureTimestamp);
    }
    if (context.receive_timestamp) {
        output.receive_timestamp = context.receive_timestamp->value();
        add_flag(output, InterpretationEventFlag::HasReceiveTimestamp);
    }
    if (context.venue_instrument_id) set_venue(output, *context.venue_instrument_id);
    add_flag(output, InterpretationEventFlag::ControlRecord);
    cursor_ = context;
    last_feed_sequence_.store(output.feed_sequence, std::memory_order_release);
    return publish_record(output, config_.publish_control_records);
}

bool InterpretationExportGate::publish_record(
    InterpretationEvent& record, bool publication_enabled) noexcept {
    if (!config_.enabled || !publication_enabled) return true;
    if (compromised_.load(std::memory_order_acquire)) return false;
    if (next_kinetic_sequence_ == std::numeric_limits<std::uint64_t>::max()) {
        overflow_count_.fetch_add(1, std::memory_order_relaxed);
        compromised_.store(true, std::memory_order_release);
        resync_required_.store(true, std::memory_order_release);
        resync_reason.store(InterpretationResyncReason::ExportOverflow,
                            std::memory_order_release);
        return false;
    }
    record.kinetic_sequence = ++next_kinetic_sequence_;
    record.producer_timestamp_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    if (channel_->try_push(record)) {
        events_exported_.fetch_add(1, std::memory_order_relaxed);
        last_kinetic_sequence_.store(record.kinetic_sequence,
                                     std::memory_order_release);
        return true;
    }
    if (config_.publish_control_records) {
        InterpretationEvent overflow = record;
        overflow.record_type = static_cast<std::uint8_t>(
            InterpretationRecordType::Control);
        overflow.control_kind = static_cast<std::uint8_t>(
            InterpretationControlKind::ExportOverflow);
        overflow.flags = static_cast<std::uint32_t>(
            InterpretationEventFlag::ControlRecord) |
            static_cast<std::uint32_t>(InterpretationEventFlag::ResyncRequired);
        (void)publish_emergency_record(overflow);
    }
    overflow_count_.fetch_add(1, std::memory_order_relaxed);
    compromised_.store(true, std::memory_order_release);
    resync_required_.store(true, std::memory_order_release);
    resync_reason.store(InterpretationResyncReason::ExportOverflow,
                        std::memory_order_release);
    return false;
}

bool InterpretationExportGate::publish_emergency_record(
    const InterpretationEvent& record) noexcept {
    std::uint8_t expected = 0;
    if (!emergency_record_state_.compare_exchange_strong(
            expected, 1, std::memory_order_acquire,
            std::memory_order_relaxed)) {
        return false;
    }
    emergency_record_ = record;
    emergency_record_state_.store(2, std::memory_order_release);
    events_exported_.fetch_add(1, std::memory_order_relaxed);
    last_kinetic_sequence_.store(record.kinetic_sequence,
                                 std::memory_order_release);
    return true;
}

void InterpretationExportGate::note_gap_detected() noexcept {
    if (!config_.enabled) return;
    gaps_observed_.fetch_add(1, std::memory_order_relaxed);
    resync_required_.store(true, std::memory_order_release);
    resync_reason.store(InterpretationResyncReason::SourceGap,
                        std::memory_order_release);
}

void InterpretationExportGate::note_gap_recovered() noexcept {
    if (!config_.enabled || compromised_.load(std::memory_order_acquire)) return;
    if (resync_reason.load(std::memory_order_acquire) ==
        InterpretationResyncReason::SourceGap) {
        resync_required_.store(false, std::memory_order_release);
        resync_reason.store(InterpretationResyncReason::None,
                            std::memory_order_release);
    }
}

void InterpretationExportGate::note_session_replacement() noexcept {
    if (!config_.enabled) return;
    resync_required_.store(true, std::memory_order_release);
    resync_reason.store(InterpretationResyncReason::SessionReplacement,
                        std::memory_order_release);
}

void InterpretationExportGate::note_quarantined() noexcept {
    if (!config_.enabled) return;
    compromised_.store(true, std::memory_order_release);
    resync_required_.store(true, std::memory_order_release);
    resync_reason.store(InterpretationResyncReason::Quarantined,
                        std::memory_order_release);
}

bool InterpretationExportGate::publish_snapshot_ready(
    const InterpretationSnapshotHeader& header) noexcept {
    if (!config_.enabled) return true;
    const lob::domain::SourceContext context{
        header.source, header.last_feed_sequence,
        lob::domain::ExchangeTimestamp{0}, std::nullopt, std::nullopt};
    InterpretationEvent output{};
    output.schema_version = config_.schema_version;
    output.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Control);
    output.control_kind = static_cast<std::uint8_t>(
        InterpretationControlKind::SnapshotReady);
    output.validity_before = static_cast<std::uint8_t>(header.validity);
    output.validity_after = static_cast<std::uint8_t>(header.validity);
    output.validity = output.validity_after;
    output.feed_id = header.source.feed_id;
    output.channel_id = header.source.channel_id;
    output.session_id = header.source.session_id;
    output.trading_day = header.source.trading_day;
    output.feed_sequence = header.last_feed_sequence.value();
    output.event_type = 0xfd;
    if (header.has_journal_sequence) {
        output.journal_sequence = header.journal_sequence;
        add_flag(output, InterpretationEventFlag::HasJournalSequence);
        last_journal_sequence_.store(header.journal_sequence,
                                     std::memory_order_release);
    }
    add_flag(output, InterpretationEventFlag::ControlRecord);
    cursor_ = context;
    last_feed_sequence_.store(output.feed_sequence, std::memory_order_release);
    return publish_record(output, config_.publish_snapshots);
}

bool InterpretationExportGate::try_consume(InterpretationEvent& event) noexcept {
    if (channel_ != nullptr && channel_->try_pop(event)) {
        const auto now = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        if (now >= event.producer_timestamp_ns) {
            last_consumer_latency_ns_.store(
                now - event.producer_timestamp_ns, std::memory_order_relaxed);
        }
        return true;
    }
    if (emergency_record_state_.load(std::memory_order_acquire) != 2) {
        return false;
    }
    event = emergency_record_;
    emergency_record_state_.store(0, std::memory_order_release);
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    if (now >= event.producer_timestamp_ns) {
        last_consumer_latency_ns_.store(
            now - event.producer_timestamp_ns, std::memory_order_relaxed);
    }
    return true;
}

std::size_t InterpretationExportGate::size_approx() const noexcept {
    return channel_ == nullptr ? 0 : channel_->size_approx();
}

void InterpretationExportGate::request_resynchronization() noexcept {
    if (!config_.enabled) return;
    resync_requests_.fetch_add(1, std::memory_order_relaxed);
    resync_required_.store(true, std::memory_order_release);
    if (resync_reason.load(std::memory_order_acquire) ==
        InterpretationResyncReason::None) {
        resync_reason.store(InterpretationResyncReason::ExportOverflow,
                            std::memory_order_release);
    }
}

bool InterpretationExportGate::reset_after_snapshot(
    const InterpretationSnapshotHeader& snapshot) noexcept {
    if (!config_.enabled || channel_ == nullptr || channel_->size_approx() != 0 ||
        !cursor_ || cursor_->feed_sequence != snapshot.last_feed_sequence ||
        cursor_->source != snapshot.source) {
        return false;
    }
    compromised_.store(false, std::memory_order_release);
    resync_required_.store(false, std::memory_order_release);
    resync_reason.store(InterpretationResyncReason::None,
                        std::memory_order_release);
    return true;
}

InterpretationExportStatus InterpretationExportGate::status() const noexcept {
    return InterpretationExportStatus{
        config_.enabled,
        compromised_.load(std::memory_order_acquire),
        resync_required_.load(std::memory_order_acquire),
        events_exported_.load(std::memory_order_relaxed),
        overflow_count_.load(std::memory_order_relaxed),
        gaps_observed_.load(std::memory_order_relaxed),
        resync_requests_.load(std::memory_order_relaxed),
        size_approx(),
        last_feed_sequence_.load(std::memory_order_acquire),
        last_kinetic_sequence_.load(std::memory_order_acquire),
        last_journal_sequence_.load(std::memory_order_acquire),
        last_consumer_latency_ns_.load(std::memory_order_relaxed),
        snapshot_feed_sequence_.load(std::memory_order_acquire),
        resync_reason.load(std::memory_order_acquire)};
}

bool InterpretationExportGate::export_snapshot(
    const LobEngine& engine, const protocol::StockDirectory& directory,
    InterpretationSnapshotWriter& writer) noexcept {
    if (!config_.enabled || !config_.publish_snapshots || !cursor_ ||
        (engine.validity() != lob::domain::StateValidity::Valid &&
         engine.validity() != lob::domain::StateValidity::Closed) ||
        !engine.check_consistency().valid()) {
        return false;
    }
    const auto digest = engine.state_digest();
    if (!digest || directory.known_instrument_count() != engine.instrument_count())
        return false;

    InterpretationSnapshotHeader header{};
    header.schema_version = config_.schema_version;
    header.source = cursor_->source;
    header.last_feed_sequence = cursor_->feed_sequence;
    header.last_kinetic_sequence = last_kinetic_sequence_.load(
        std::memory_order_acquire);
    const auto journal_sequence = last_journal_sequence_.load(
        std::memory_order_acquire);
    if (journal_sequence != 0) {
        header.journal_sequence = journal_sequence;
        header.has_journal_sequence = true;
    }
    header.validity = engine.validity();
    header.state_digest = *digest;
    header.instrument_count = engine.instrument_count();
    header.active_order_count = engine.active_order_count();
    if (!writer.begin(header)) {
        writer.abort();
        return false;
    }

    const auto venue_for = [&](std::uint32_t internal_id,
                               std::uint32_t& venue) noexcept {
        bool found = false;
        directory.for_each_known([&](std::uint32_t locate,
                                     const protocol::InstrumentInfo& info) {
            if (info.internal_instrument_id == internal_id) {
                venue = locate;
                found = true;
            }
        });
        return found;
    };

    bool valid = true;
    std::uint64_t priority = 0;
    engine.for_each_snapshot_record(
        [&](const LobEngine::SnapshotInstrument& instrument) {
            if (!valid) return;
            InterpretationInstrument output{};
            output.instrument_id = instrument.stock_id;
            output.venue_instrument_id = 0;
            if (!venue_for(instrument.stock_id, output.venue_instrument_id)) {
                valid = false;
                return;
            }
            output.price_scale = instrument.price_scale;
            output.round_lot_size = instrument.round_lot_size;
            output.trading_state = instrument.trading_state;
            output.last_trade_price_ticks = instrument.last_trade_price;
            output.cumulative_volume = instrument.cumulative_volume;
            std::memcpy(output.symbol.data(), &instrument.ticker,
                        sizeof(instrument.ticker));
            if (!writer.write_instrument(output)) valid = false;
        },
        [&](const LobEngine::SnapshotOrder& order) {
            if (!valid) return;
            InterpretationOrder output{};
            output.instrument_id = order.stock_id;
            std::uint32_t venue = 0;
            if (!venue_for(order.stock_id, venue)) {
                valid = false;
                return;
            }
            output.venue_instrument_id = venue;
            output.order_id = order.order_id;
            output.price_ticks = static_cast<std::int64_t>(order.price);
            output.quantity = order.shares;
            output.side = order.side == 'B' ? 1 : 2;
            output.participant = order.participant;
            output.time_priority = priority++;
            if (!writer.write_order(output)) valid = false;
        });
    if (!valid || !writer.end()) {
        writer.abort();
        return false;
    }
    if (!publish_snapshot_ready(header)) return false;
    snapshot_feed_sequence_.store(header.last_feed_sequence.value(),
                                  std::memory_order_release);
    return true;
}

}  // namespace core
