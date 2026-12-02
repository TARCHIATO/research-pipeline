#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/JournalFile.h"

namespace {

using namespace lob::domain;
using core::journal::JournalBatchCodec;
using core::journal::JournalFileReadLease;
using core::journal::JournalFileScanner;
using core::journal::JournalFileWriter;
using core::journal::JournalScanStatus;
using core::journal::JournalSyncMode;

std::filesystem::path path_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    return std::filesystem::temp_directory_path() /
           (std::string("lob_journal_v2_") + suffix + "_" +
            std::to_string(pid));
}

SourceContext context(std::uint64_t sequence, FeedId feed = FeedId{1}) {
    const auto session = SessionId::from_text("JFILE00001");
    assert(session);
    return {{feed, ChannelId{2}, *session, TradingDay{20260822}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1000},
            std::nullopt, std::nullopt, VenueInstrumentId{77},
            VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
    const auto parsed = Price::from(value, 4);
    assert(parsed);
    return *parsed;
}

std::vector<NormalizedEvent> events(std::uint64_t sequence,
                                    FeedId feed = FeedId{1}) {
    return {
        {context(sequence, feed), AddOrderEvent{
            InstrumentId{0}, OrderId{sequence}, Side::Buy, Quantity{50},
            price(100 + sequence), std::nullopt}},
        {context(sequence + 1, feed), ExecuteOrderEvent{
            OrderId{sequence}, Quantity{10}, MatchId{1000 + sequence},
            std::nullopt, true}},
    };
}

std::vector<std::uint8_t> batch(std::uint64_t journal_sequence,
                                std::uint64_t feed_sequence = 10,
                                FeedId feed = FeedId{1}) {
    const auto encoded = JournalBatchCodec::encode(
        events(feed_sequence, feed), journal_sequence);
    assert(encoded);
    return *encoded;
}

void write_bytes(const std::filesystem::path& path,
                 std::span<const std::uint8_t> bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    assert(output);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    output.flush();
    assert(output);
}

void test_append_lock_reopen_and_scan() {
    const auto path = path_for("append");
    std::filesystem::remove(path);
    {
        JournalFileWriter writer(path.string());
        assert(writer.is_open() && writer.committed_bytes() == 0);
        assert(writer.append(events(10), 100));
        assert(writer.last_journal_sequence() == 101);
        JournalFileWriter competing(path.string());
        assert(!competing.is_open());
        const auto size = writer.committed_bytes();
        assert(!writer.append(events(12), 103));
        assert(writer.committed_bytes() == size);
        assert(!writer.append(events(12, FeedId{9}), 102));
        assert(writer.append(events(12), 102));
    }

    std::uint64_t visited = 0;
    const auto scan = JournalFileScanner::scan(path.string(), {},
        [&](const auto& decoded) {
            visited += decoded.events.size();
            return true;
        });
    assert(scan.status == JournalScanStatus::Complete);
    assert(scan.batch_count == 2 && scan.event_count == 4 && visited == 4);
    assert(scan.first_journal_sequence == 100 &&
           scan.last_journal_sequence == 103);
    const auto first_boundary = batch(100, 10).size();
    const auto prefix = JournalFileScanner::scan(
        path.string(), {}, {}, first_boundary);
    assert(prefix.requested_prefix_digest.has_value());
    assert(prefix.requested_prefix_last_journal_sequence == 101);
    const auto inside_frame = JournalFileScanner::scan(
        path.string(), {}, {}, first_boundary - 1);
    assert(!inside_frame.requested_prefix_digest);

    {
        JournalFileWriter reopened(path.string());
        assert(reopened.is_open() && reopened.last_journal_sequence() == 103);
        assert(reopened.append(events(14), 104));
    }
    const auto rescanned = JournalFileScanner::scan(path.string());
    assert(rescanned.status == JournalScanStatus::Complete &&
           rescanned.batch_count == 3 && rescanned.last_journal_sequence == 105);
    const auto whole = JournalFileScanner::scan(
        path.string(), {}, {}, rescanned.committed_bytes);
    assert(whole.requested_prefix_digest == rescanned.committed_digest);
    assert(whole.requested_prefix_last_journal_sequence == 105);
    std::filesystem::remove(path);
}

void test_every_torn_prefix_is_recoverable_only_as_tail() {
    const auto path = path_for("torn");
    const auto first = batch(100, 10);
    const auto second = batch(102, 12);
    std::vector<std::uint8_t> bytes = first;
    for (std::size_t prefix = 1; prefix < second.size(); ++prefix) {
        bytes.resize(first.size());
        bytes.insert(bytes.end(), second.begin(), second.begin() + prefix);
        write_bytes(path, bytes);
        const auto scan = JournalFileScanner::scan(path.string());
        assert(scan.status == JournalScanStatus::IncompleteTail);
        assert(scan.committed_bytes == first.size());
        assert(scan.batch_count == 1 && scan.last_journal_sequence == 101);
    }

    bytes.resize(first.size());
    bytes.insert(bytes.end(), second.begin(), second.end() - 8);
    write_bytes(path, bytes);
    {
        JournalFileWriter strict(path.string(), {}, JournalSyncMode::Data, false);
        assert(!strict.is_open());
    }
    {
        JournalFileWriter repaired(path.string());
        assert(repaired.is_open() && repaired.recovered_incomplete_tail());
        assert(repaired.committed_bytes() == first.size());
        assert(std::filesystem::file_size(path) == first.size());
        assert(repaired.append(events(12), 102));
    }
    const auto scan = JournalFileScanner::scan(path.string());
    assert(scan.status == JournalScanStatus::Complete && scan.batch_count == 2);
    std::filesystem::remove(path);
}

void test_committed_corruption_is_never_repaired() {
    const auto path = path_for("corrupt");
    auto bytes = batch(100);
    bytes[JournalBatchCodec::header_size + 8] ^= 1;
    write_bytes(path, bytes);
    const auto original_size = std::filesystem::file_size(path);
    const auto scan = JournalFileScanner::scan(path.string());
    assert(scan.status == JournalScanStatus::Corrupt);
    JournalFileWriter writer(path.string());
    assert(!writer.is_open());
    assert(std::filesystem::file_size(path) == original_size);

    bytes = batch(100);
    std::fill(bytes.end() - 8, bytes.end(), 0);
    write_bytes(path, bytes);
    assert(JournalFileScanner::scan(path.string()).status ==
           JournalScanStatus::Corrupt);
    std::filesystem::remove(path);
}

void test_cross_batch_continuity_and_visitor_policy() {
    const auto path = path_for("continuity");
    auto bytes = batch(100, 10);
    const auto gap = batch(103, 12);
    bytes.insert(bytes.end(), gap.begin(), gap.end());
    write_bytes(path, bytes);
    assert(JournalFileScanner::scan(path.string()).status ==
           JournalScanStatus::Corrupt);

    bytes = batch(100, 10);
    const auto foreign = batch(102, 12, FeedId{9});
    bytes.insert(bytes.end(), foreign.begin(), foreign.end());
    write_bytes(path, bytes);
    assert(JournalFileScanner::scan(path.string()).status ==
           JournalScanStatus::Corrupt);

    write_bytes(path, batch(100));
    const auto rejected = JournalFileScanner::scan(path.string(), {},
        [](const auto&) { return false; });
    assert(rejected.status == JournalScanStatus::VisitorRejected);
    assert(rejected.committed_bytes == std::filesystem::file_size(path));
    std::filesystem::remove(path);
}

void test_read_lease_is_stable_and_excludes_writer() {
#ifndef _WIN32
    const auto path = path_for("lease");
    const auto alias = path_for("lease_alias");
    const auto displaced = path_for("lease_displaced");
    std::filesystem::remove(path);
    std::filesystem::remove(alias);
    std::filesystem::remove(displaced);
    {
        JournalFileWriter writer(path.string());
        assert(writer.is_open());
        assert(writer.append(events(10), 100));
    }

    JournalFileReadLease lease(path.string());
    assert(lease.acquired());
    const auto path_scan = JournalFileScanner::scan(path.string());
    const auto lease_scan = lease.scan();
    assert(lease_scan.status == JournalScanStatus::Complete);
    assert(lease_scan.committed_bytes == path_scan.committed_bytes);
    assert(lease_scan.committed_digest == path_scan.committed_digest);
    assert(lease_scan.last_journal_sequence == 101);

    std::filesystem::create_hard_link(path, alias);
    JournalFileReadLease alias_lease(alias.string());
    assert(alias_lease.acquired() && lease.same_file(alias_lease));
    JournalFileWriter blocked_writer(path.string());
    assert(!blocked_writer.is_open());

    JournalFileReadLease moved(std::move(lease));
    assert(!lease.acquired() && moved.acquired());
    assert(moved.same_file(alias_lease));

    std::filesystem::rename(path, displaced);
    write_bytes(path, batch(900, 90));
    const auto replacement_scan = JournalFileScanner::scan(path.string());
    assert(replacement_scan.last_journal_sequence == 901);
    const auto held_scan = moved.scan();
    assert(held_scan.last_journal_sequence == 101);
    assert(held_scan.committed_digest == path_scan.committed_digest);

    alias_lease = JournalFileReadLease(path.string());
    assert(alias_lease.acquired() && !moved.same_file(alias_lease));
    moved = JournalFileReadLease(path.string());
    assert(moved.acquired() && moved.same_file(alias_lease));
    JournalFileWriter replacement_blocked(path.string());
    assert(!replacement_blocked.is_open());

    alias_lease = JournalFileReadLease("/path/that/does/not/exist");
    assert(!alias_lease.acquired());
    moved = JournalFileReadLease("/path/that/does/not/exist");
    assert(!moved.acquired());
    JournalFileWriter unblocked_writer(path.string());
    assert(unblocked_writer.is_open());

    std::filesystem::remove(path);
    std::filesystem::remove(alias);
    std::filesystem::remove(displaced);
#endif
}

}  // namespace

int main() {
    test_append_lock_reopen_and_scan();
    test_every_torn_prefix_is_recoverable_only_as_tail();
    test_committed_corruption_is_never_repaired();
    test_cross_batch_continuity_and_visitor_policy();
    test_read_lease_is_stable_and_excludes_writer();
    std::cout << "Crash-safe journal file tests passed\n";
    return 0;
}
