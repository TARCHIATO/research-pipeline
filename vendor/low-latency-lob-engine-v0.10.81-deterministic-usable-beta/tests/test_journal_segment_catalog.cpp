#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/JournalSegmentCatalog.h"

namespace {

using core::journal::JournalSegmentCatalog;
using core::journal::JournalSegmentCatalogCodec;
using core::journal::JournalSegmentCatalogError;
using core::journal::JournalSegmentCatalogFile;
using core::journal::JournalSegmentCatalogLimits;
using core::journal::JournalSegmentDescriptor;
using core::journal::JournalSegmentState;
using lob::domain::ChannelId;
using lob::domain::FeedId;
using lob::domain::SessionId;
using lob::domain::SourceIdentity;
using lob::domain::TradingDay;
using lob::utils::Sha256;

SourceIdentity source(FeedId feed = FeedId{1}) {
    const auto session = SessionId::from_text("SEGMENT001");
    assert(session);
    return {feed, ChannelId{3}, *session, TradingDay{20260822}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index) {
        value[index] = static_cast<std::uint8_t>(seed + index);
    }
    return value;
}

Sha256::Digest empty_digest() {
    return Sha256{}.finish();
}

JournalSegmentDescriptor populated(
    std::uint64_t id, JournalSegmentState state, std::uint64_t first,
    std::uint64_t count, Sha256::Digest content,
    Sha256::Digest previous) {
    return {id,
            state,
            1000 + count,
            count,
            first,
            first + count - 1,
            source(),
            content,
            previous};
}

JournalSegmentCatalog canonical(std::uint64_t generation = 44) {
    const auto anchor = digest(91);
    const auto first = digest(1);
    const auto second = digest(33);
    return {generation,
            {populated(7, JournalSegmentState::Sealed, 100, 10, first, anchor),
             populated(8, JournalSegmentState::Sealed, 110, 5, second, first),
             populated(9, JournalSegmentState::Active, 115, 2, digest(65),
                       second)}};
}

std::filesystem::path path_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           (std::string("lob_segment_catalog_") + suffix + "_" +
            std::to_string(pid) + "_" + std::to_string(nonce));
}

void remove_artifacts(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".tmp");
    for (std::size_t index = 1;
         index <= JournalSegmentCatalogFile::maximum_retention_count; ++index) {
        std::filesystem::remove(
            path.string() + ".bak." + std::to_string(index));
    }
}

void test_round_trip_and_empty_active_segment() {
    const auto expected = canonical();
    const auto encoded = JournalSegmentCatalogCodec::encode(expected);
    assert(encoded);
    const auto decoded = JournalSegmentCatalogCodec::decode(*encoded);
    assert(decoded && decoded.catalog == expected);

    auto empty_active = expected;
    empty_active.segments.back() = JournalSegmentDescriptor{
        9, JournalSegmentState::Active, 0, 0, std::nullopt, std::nullopt,
        std::nullopt, empty_digest(), empty_active.segments[1].content_digest};
    const auto empty_encoded = JournalSegmentCatalogCodec::encode(empty_active);
    assert(empty_encoded);
    const auto empty_decoded = JournalSegmentCatalogCodec::decode(*empty_encoded);
    assert(empty_decoded && empty_decoded.catalog == empty_active);
}

void test_every_truncation_and_corruption_fails_closed() {
    const auto encoded = JournalSegmentCatalogCodec::encode(canonical());
    assert(encoded);
    for (std::size_t size = 0; size < encoded->size(); ++size) {
        const auto decoded = JournalSegmentCatalogCodec::decode(
            std::span<const std::uint8_t>{*encoded}.first(size));
        assert(!decoded);
    }
    for (std::size_t index = 0; index < encoded->size(); ++index) {
        auto corrupt = *encoded;
        corrupt[index] ^= 0x80;
        assert(!JournalSegmentCatalogCodec::decode(corrupt));
    }
    auto trailing = *encoded;
    trailing.push_back(0);
    const auto rejected = JournalSegmentCatalogCodec::decode(trailing);
    assert(!rejected &&
           rejected.error == JournalSegmentCatalogError::TrailingBytes);

    auto unsupported = *encoded;
    unsupported[8] = 2;
    const auto version = JournalSegmentCatalogCodec::decode(unsupported);
    assert(!version &&
           version.error == JournalSegmentCatalogError::UnsupportedFormat);
}

void expect_invalid(const JournalSegmentCatalog& catalog) {
    assert(!JournalSegmentCatalogCodec::encode(catalog));
}

void test_structural_and_continuity_invariants() {
    expect_invalid({});

    auto value = canonical();
    value.segments.front().state = JournalSegmentState::Active;
    expect_invalid(value);

    value = canonical();
    value.segments[1].segment_id = 10;
    expect_invalid(value);

    value = canonical();
    value.segments[1].previous_segment_digest = digest(88);
    expect_invalid(value);

    value = canonical();
    value.segments[1].first_journal_sequence = 111;
    value.segments[1].last_journal_sequence = 115;
    expect_invalid(value);

    value = canonical();
    value.segments[1].source = source(FeedId{9});
    expect_invalid(value);

    value = canonical();
    value.segments[1].event_count = 6;
    expect_invalid(value);

    value = canonical();
    value.segments[1].content_digest = {};
    expect_invalid(value);

    value = canonical();
    value.segments.front().segment_id = 0;
    expect_invalid(value);

    value = canonical();
    value.segments.front().previous_segment_digest = {};
    expect_invalid(value);

    value = canonical();
    value.segments.back() = JournalSegmentDescriptor{
        9, JournalSegmentState::Sealed, 0, 0, std::nullopt, std::nullopt,
        std::nullopt, empty_digest(), value.segments[1].content_digest};
    expect_invalid(value);

    value = canonical();
    value.segments.back() = JournalSegmentDescriptor{
        9, JournalSegmentState::Active, 0, 0, std::nullopt, std::nullopt,
        std::nullopt, digest(4), value.segments[1].content_digest};
    expect_invalid(value);
}

void test_limits_are_enforced_before_allocation() {
    const auto value = canonical();
    JournalSegmentCatalogLimits limits;
    limits.maximum_segments = 2;
    assert(!JournalSegmentCatalogCodec::encode(value, limits));
    const auto encoded = JournalSegmentCatalogCodec::encode(value);
    assert(encoded);
    const auto decoded = JournalSegmentCatalogCodec::decode(*encoded, limits);
    assert(!decoded && decoded.error == JournalSegmentCatalogError::LimitExceeded);

    limits.maximum_segments = 10;
    limits.maximum_catalog_bytes = encoded->size() - 1;
    assert(!JournalSegmentCatalogCodec::encode(value, limits));
    const auto bytes = JournalSegmentCatalogCodec::decode(*encoded, limits);
    assert(!bytes && bytes.error == JournalSegmentCatalogError::LimitExceeded);
}

void test_file_round_trip_and_retention() {
    const auto path = path_for("retention");
    remove_artifacts(path);
    const auto first = canonical(1);
    const auto second = canonical(2);
    const auto third = canonical(3);

    {
        std::ofstream stale(path.string() + ".tmp",
                            std::ios::binary | std::ios::trunc);
        stale << "stale partial catalog";
    }
    assert(JournalSegmentCatalogFile::write(path.string(), first, 2));
    assert(JournalSegmentCatalogFile::restore(path.string()) == first);
    assert(!std::filesystem::exists(path.string() + ".tmp"));

    assert(JournalSegmentCatalogFile::write(path.string(), second, 2));
    assert(JournalSegmentCatalogFile::write(path.string(), third, 2));
    assert(JournalSegmentCatalogFile::restore(path.string()) == third);
    assert(JournalSegmentCatalogFile::restore(path.string() + ".bak.1") ==
           second);
    assert(JournalSegmentCatalogFile::restore(path.string() + ".bak.2") ==
           first);
    remove_artifacts(path);
}

void test_file_rejects_invalid_inputs_and_bounds() {
    const auto path = path_for("invalid");
    remove_artifacts(path);
    assert(!JournalSegmentCatalogFile::write("", canonical()));
    assert(!JournalSegmentCatalogFile::write(path.string(), canonical(), 0));
    assert(!JournalSegmentCatalogFile::write(
        path.string(), canonical(),
        JournalSegmentCatalogFile::maximum_retention_count + 1));

    auto invalid = canonical();
    invalid.segments.back().previous_segment_digest = digest(99);
    assert(!JournalSegmentCatalogFile::write(path.string(), invalid));

    JournalSegmentCatalogLimits limits;
    limits.maximum_catalog_bytes = 64;
    assert(!JournalSegmentCatalogFile::write(path.string(), canonical(), 2,
                                             nullptr, limits));
    assert(!std::filesystem::exists(path));
    remove_artifacts(path);
}

}  // namespace

int main() {
    test_round_trip_and_empty_active_segment();
    test_every_truncation_and_corruption_fails_closed();
    test_structural_and_continuity_invariants();
    test_limits_are_enforced_before_allocation();
    test_file_round_trip_and_retention();
    test_file_rejects_invalid_inputs_and_bounds();
    std::cout << "Journal segment catalog tests passed\n";
    return 0;
}
