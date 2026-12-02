#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <span>
#include <vector>

#include "core/SnapshotRecordCodec.h"

namespace {

using core::portable::DecodeError;
using core::snapshot::MatchRecord;
using core::snapshot::SnapshotRecordCodec;
using core::snapshot::StockDirectoryRecord;
using core::snapshot::StructuralRecord;

std::vector<StructuralRecord> records() {
    LobEngine::SnapshotInstrument instrument{
        7, UINT64_C(0x20202020434241), 'T', 1'250'000, 9'000, 4, 100};
    std::array<char, 8> participant{'M', 'P', 'I', 'D'};
    LobEngine::SnapshotOrder order{
        UINT64_C(0xfedcba9876543210), 1'249'900, 75, 7, 'B', participant};

    protocol::InstrumentInfo info{};
    std::memcpy(info.ticker, "ABC     ", 8);
    info.round_lot_size = 100;
    info.trading_state = 'T';
    info.known = true;
    info.internal_instrument_id = 7;

    LobEngine::MatchState match{
        7, LobEngine::MatchKind::DisplayedExecution, 'B', true, true, true,
        42, 25, 1'250'000, 90, 91'000, 99};
    return {instrument, order, StockDirectoryRecord{321, info},
            MatchRecord{500, match}};
}

void test_all_structural_records_round_trip_canonically() {
    for (const auto& record : records()) {
        const auto encoded = SnapshotRecordCodec::encode(record);
        assert(encoded && encoded->size() > SnapshotRecordCodec::frame_header_size);
        const auto decoded = SnapshotRecordCodec::decode_one(*encoded);
        assert(decoded && decoded.error == DecodeError::None);
        assert(decoded.consumed == encoded->size());
        const auto reencoded = SnapshotRecordCodec::encode(*decoded.record);
        assert(reencoded && *reencoded == *encoded);
    }
}

void test_concatenated_stream_decodes_one_bounded_record_at_a_time() {
    std::vector<std::uint8_t> stream;
    std::vector<std::vector<std::uint8_t>> encoded;
    for (const auto& record : records()) {
        encoded.push_back(*SnapshotRecordCodec::encode(record));
        stream.insert(stream.end(), encoded.back().begin(), encoded.back().end());
    }

    std::size_t offset = 0;
    std::size_t count = 0;
    while (offset < stream.size()) {
        const auto decoded = SnapshotRecordCodec::decode_one(
            std::span<const std::uint8_t>{stream}.subspan(offset));
        assert(decoded && decoded.consumed == encoded[count].size());
        offset += decoded.consumed;
        ++count;
    }
    assert(offset == stream.size() && count == encoded.size());
}

void test_every_truncated_frame_prefix_is_rejected() {
    for (const auto& record : records()) {
        const auto encoded = *SnapshotRecordCodec::encode(record);
        for (std::size_t size = 0; size < encoded.size(); ++size) {
            const auto decoded = SnapshotRecordCodec::decode_one(
                std::span<const std::uint8_t>{encoded.data(), size});
            assert(!decoded);
            assert(decoded.error == DecodeError::Truncated);
        }
    }
}

void test_unknown_oversized_and_trailing_records_are_rejected() {
    auto unsupported = *SnapshotRecordCodec::encode(records().front());
    unsupported[0] = 99;
    auto decoded = SnapshotRecordCodec::decode_one(unsupported);
    assert(!decoded && decoded.error == DecodeError::UnsupportedRecord);

    const std::array<std::uint8_t, 5> oversized{
        1, 1, 4, 0, 0};  // 1025 little-endian bytes.
    decoded = SnapshotRecordCodec::decode_one(oversized);
    assert(!decoded && decoded.error == DecodeError::RecordTooLarge);

    auto trailing = *SnapshotRecordCodec::encode(records().front());
    ++trailing[1];
    trailing.push_back(0);
    decoded = SnapshotRecordCodec::decode_one(trailing);
    assert(!decoded && decoded.error == DecodeError::TrailingBytes);
}

void test_invalid_structural_fields_fail_closed() {
    auto invalid_order = std::get<LobEngine::SnapshotOrder>(records()[1]);
    invalid_order.shares = 0;
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_order}));

    auto invalid_instrument = std::get<LobEngine::SnapshotInstrument>(records()[0]);
    invalid_instrument.price_scale = lob::domain::Price::maximum_scale + 1;
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_instrument}));

    auto invalid_directory = std::get<StockDirectoryRecord>(records()[2]);
    invalid_directory.instrument.known = false;
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_directory}));

    auto invalid_match = std::get<MatchRecord>(records()[3]);
    invalid_match.state.kind = LobEngine::MatchKind::CrossTrade;
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_match}));

    auto bad_side = *SnapshotRecordCodec::encode(records()[1]);
    bad_side[SnapshotRecordCodec::frame_header_size + 18] = 'X';
    const auto decoded = SnapshotRecordCodec::decode_one(bad_side);
    assert(!decoded && decoded.error == DecodeError::InvalidRecord);

    auto bad_boolean = *SnapshotRecordCodec::encode(records()[2]);
    bad_boolean[SnapshotRecordCodec::frame_header_size + 17] = 2;
    const auto boolean_result = SnapshotRecordCodec::decode_one(bad_boolean);
    assert(!boolean_result && boolean_result.error == DecodeError::InvalidBoolean);
}

}  // namespace

int main() {
    test_all_structural_records_round_trip_canonically();
    test_concatenated_stream_decodes_one_bounded_record_at_a_time();
    test_every_truncated_frame_prefix_is_rejected();
    test_unknown_oversized_and_trailing_records_are_rejected();
    test_invalid_structural_fields_fail_closed();
    std::cout << "Snapshot structural record codec tests passed\n";
    return 0;
}
