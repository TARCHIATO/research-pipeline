#include <cassert>
#include <cstdint>
#include <iostream>

#include "core/InterpretationReplayHistory.h"

namespace {

using namespace core::interpretation;
using namespace core;

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.kinetic_sequence = sequence;
    value.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.validity = value.validity_before = value.validity_after = 0;
    value.flags = static_cast<std::uint32_t>(InterpretationEventFlag::QualityRecord);
    value.commit_succeeded = 1;
    return value;
}

void test_bounded_contiguous_window() {
    InterpretationReplayHistory history({3, 4096});
    assert(history.enabled());
    assert(history.append(event(10)));
    assert(history.append(event(11)));
    assert(history.append(event(12)));

    const auto complete = history.range_after(9);
    assert(complete && complete.range->first_sequence == 10 &&
           complete.range->last_sequence == 12 && complete.range->frames.size() == 3);
    assert(history.range_after(8).error == ReplayHistoryError::BeforeWindow);
    assert(history.range_after(13).error == ReplayHistoryError::AheadOfWindow);
    assert(history.range_after(12) && history.range_after(12).range->frames.empty());

    assert(history.append(event(13)));
    assert(history.stats().evictions == 1);
    assert(history.range_after(9).error == ReplayHistoryError::BeforeWindow);
    const auto suffix = history.range_after(10);
    assert(suffix && suffix.range->first_sequence == 11 &&
           suffix.range->last_sequence == 13 && suffix.range->frames.size() == 3);
}

void test_reset_and_append_boundaries() {
    InterpretationReplayHistory history({8, 4096});
    assert(history.append(event(20)));
    assert(!history.append(event(22)));
    assert(history.stats().append_failures == 1);
    history.reset_after_snapshot(100);
    assert(history.stats().resets == 1);
    assert(history.range_after(100).error == ReplayHistoryError::Empty);
    assert(history.append(event(101)));
    assert(history.range_after(100));

    InterpretationReplayHistory disabled({0, 4096});
    assert(!disabled.enabled() && !disabled.append(event(1)));
    assert(disabled.range_after(0).error == ReplayHistoryError::Disabled);
}

}  // namespace

int main() {
    test_bounded_contiguous_window();
    test_reset_and_append_boundaries();
    std::cout << "Interpretation replay history tests passed\n";
    return 0;
}
