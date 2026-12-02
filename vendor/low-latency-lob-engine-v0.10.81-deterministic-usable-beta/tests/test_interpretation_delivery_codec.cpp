#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

#include "core/InterpretationDeliveryCodec.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.schema_version = InterpretationSnapshotHeader::current_schema_version;
    value.kinetic_sequence = sequence;
    value.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    value.validity = value.validity_before = value.validity_after =
        static_cast<std::uint8_t>(StateValidity::Valid);
    return value;
}

InterpretationDeliveryRecord round_trip(
    const InterpretationDeliveryRecord& input) {
    const auto encoded = InterpretationDeliveryRecordCodec::encode(input);
    assert(encoded);
    auto with_trailing = *encoded;
    with_trailing.push_back(0xaa);
    const auto decoded = InterpretationDeliveryRecordCodec::decode_one(
        with_trailing);
    assert(decoded && decoded.consumed == encoded->size());
    return *decoded.record;
}

void test_all_record_shapes_round_trip() {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.transaction_id = 1;
    record.snapshot_header.validity = StateValidity::Valid;
    record.snapshot_header.last_kinetic_sequence = 9;
    assert(round_trip(record).snapshot_header.last_kinetic_sequence == 9);

    record = {};
    record.type = DeliveryRecordType::SnapshotInstrument;
    record.transaction_id = 1;
    record.instrument.instrument_id = 7;
    record.instrument.price_scale = 4;
    assert(round_trip(record).instrument.instrument_id == 7);

    record = {};
    record.type = DeliveryRecordType::SnapshotOrder;
    record.transaction_id = 1;
    record.order.instrument_id = 7;
    record.order.order_id = 99;
    record.order.price_ticks = 1234;
    record.order.quantity = 10;
    record.order.side = 1;
    assert(round_trip(record).order.order_id == 99);

    record = {};
    record.type = DeliveryRecordType::SnapshotCommit;
    record.transaction_id = 1;
    assert(round_trip(record).type == DeliveryRecordType::SnapshotCommit);

    record = {};
    record.type = DeliveryRecordType::ReplayBegin;
    record.transaction_id = 2;
    record.replay_header.request_id = 4;
    record.replay_header.status = ControlResponseStatus::ReplayAvailable;
    record.replay_header.server_kinetic_sequence = 10;
    record.replay_header.replay_first_sequence = 10;
    record.replay_header.replay_last_sequence = 10;
    record.replay_header.replay_frame_count = 1;
    assert(round_trip(record).replay_header.replay_frame_count == 1);

    record = {};
    record.type = DeliveryRecordType::ReplayEvent;
    record.transaction_id = 2;
    record.event = event(10);
    assert(round_trip(record).event.kinetic_sequence == 10);

    record = {};
    record.type = DeliveryRecordType::ReplayCommit;
    record.transaction_id = 2;
    assert(round_trip(record).type == DeliveryRecordType::ReplayCommit);

    record = {};
    record.type = DeliveryRecordType::LiveEvent;
    record.event = event(11);
    assert(round_trip(record).event.kinetic_sequence == 11);
}

void test_invalid_identity_payload_and_limits_are_rejected() {
    InterpretationDeliveryRecord live{};
    live.type = DeliveryRecordType::LiveEvent;
    live.transaction_id = 1;
    live.event = event(1);
    assert(!InterpretationDeliveryRecordCodec::encode(live));

    InterpretationDeliveryRecord commit{};
    commit.type = DeliveryRecordType::ReplayCommit;
    assert(!InterpretationDeliveryRecordCodec::encode(commit));

    live.transaction_id = 0;
    const auto encoded = InterpretationDeliveryRecordCodec::encode(live);
    assert(encoded);
    DeliveryRecordCodecLimits limits;
    limits.maximum_record_bytes =
        static_cast<std::uint32_t>(encoded->size() - 1);
    assert(!InterpretationDeliveryRecordCodec::encode(live, limits));
    assert(InterpretationDeliveryRecordCodec::decode_one(*encoded, limits).error ==
           DeliveryRecordDecodeError::RecordTooLarge);
}

void test_truncation_corruption_and_type_mismatch_fail_closed() {
    InterpretationDeliveryRecord live{};
    live.type = DeliveryRecordType::LiveEvent;
    live.event = event(3);
    const auto encoded = InterpretationDeliveryRecordCodec::encode(live);
    assert(encoded);
    assert(InterpretationDeliveryRecordCodec::decode_one(
        std::span<const std::uint8_t>{encoded->data(), 12}).error ==
        DeliveryRecordDecodeError::Truncated);
    auto corrupt = *encoded;
    corrupt[InterpretationDeliveryRecordCodec::header_size] ^= 1;
    assert(InterpretationDeliveryRecordCodec::decode_one(corrupt).error ==
           DeliveryRecordDecodeError::IntegrityMismatch);

    auto mismatch = *encoded;
    mismatch[10] = static_cast<std::uint8_t>(
        DeliveryRecordType::SnapshotBegin);
    // The altered type makes the transaction identity invalid before payload
    // decoding can be confused.
    assert(InterpretationDeliveryRecordCodec::decode_one(mismatch).error ==
           DeliveryRecordDecodeError::InvalidHeader);
}

}  // namespace

int main() {
    test_all_record_shapes_round_trip();
    test_invalid_identity_payload_and_limits_are_rejected();
    test_truncation_corruption_and_type_mismatch_fail_closed();
    std::cout << "interpretation delivery codec tests passed\n";
    return 0;
}
