#include "kinetic/contract/CanonicalRecord.h"

#include <cmath>
#include <cstring>

namespace kinetic::contract {

bool isFinite(const CanonicalRecord& record) noexcept {
    if ((record.flags & FlagHasSignalPayload) == 0U) {
        return true;
    }

    SignalPayloadView view{};
    static_assert(sizeof(view) <= sizeof(record.signal_payload));
    std::memcpy(&view, record.signal_payload.data(), sizeof(view));
    return std::isfinite(view.drift) && std::isfinite(view.imbalance) &&
           std::isfinite(view.shear_trace) && std::isfinite(view.pressure) &&
           std::isfinite(view.support_score);
}

bool hasKnownEventType(const EventType type) noexcept {
    switch (type) {
        case EventType::Add:
        case EventType::Cancel:
        case EventType::Execute:
        case EventType::Delete:
        case EventType::Replace:
            return true;
        case EventType::Invalid:
            return false;
    }
    return false;
}

bool hasKnownSide(const Side side) noexcept {
    return side == Side::Undefined || side == Side::Bid || side == Side::Ask;
}

bool validate(const CanonicalRecord& record) noexcept {
    if (!hasKnownEventType(record.event_type) || !hasKnownSide(record.side)) {
        return false;
    }
    if (record.kinetic_sequence == kSequenceNone ||
        record.feed_sequence == kSequenceNone || record.instrument_id == 0U) {
        return false;
    }
    if (record.event_type == EventType::Add && record.order_id == 0U) {
        return false;
    }
    return isFinite(record);
}

}  // namespace kinetic::contract
