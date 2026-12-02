#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/SegmentedJournal.h"

namespace {

using core::journal::JournalFileScanner;
using core::journal::JournalFileWriter;
using core::journal::JournalBatchCodec;
using core::journal::JournalScanStatus;
using core::journal::JournalSegmentCatalog;
using core::journal::JournalSegmentCatalogFile;
using core::journal::JournalSegmentCatalogIdentity;
using core::journal::JournalSegmentDescriptor;
using core::journal::JournalSegmentLayout;
using core::journal::JournalSegmentState;
using core::journal::SegmentedJournalLimits;
using core::journal::SegmentedJournalScanner;
using core::journal::SegmentedJournalStatus;
using lob::domain::AdapterExtensionEvent;
using lob::domain::ChannelId;
using lob::domain::ExchangeTimestamp;
using lob::domain::FeedId;
using lob::domain::FeedSequence;
using lob::domain::NormalizedEvent;
using lob::domain::SessionId;
using lob::domain::SourceContext;
using lob::domain::SourceIdentity;
using lob::domain::TradingDay;
using lob::domain::VenueInstrumentId;
using lob::domain::VenueTrackingNumber;
using lob::utils::Sha256;

SourceIdentity source(FeedId feed = FeedId{1}) {
    const auto session = SessionId::from_text("SEGSCAN001");
    assert(session);
    return {feed, ChannelId{5}, *session, TradingDay{20260822}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index) {
        value[index] = static_cast<std::uint8_t>(seed + index);
    }
    return value;
}

SourceContext context(std::uint64_t sequence, FeedId feed) {
    return {source(feed), FeedSequence{sequence},
            ExchangeTimestamp{sequence * 1000}, std::nullopt, std::nullopt,
            VenueInstrumentId{7}, VenueTrackingNumber{9}};
}

std::vector<NormalizedEvent> events(std::uint64_t first, std::size_t count,
                                    FeedId feed = FeedId{1}) {
    std::vector<NormalizedEvent> result;
    result.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        AdapterExtensionEvent extension{};
        extension.type_code = 0xF1;
        extension.payload_size = 1;
        extension.payload[0] = static_cast<std::byte>(first + index);
        result.push_back({context(first + index, feed), extension});
    }
    return result;
}

std::string unique_base(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return (std::filesystem::temp_directory_path() /
            (std::string("lob_segmented_scan_") + suffix + "_" +
             std::to_string(pid) + "_" + std::to_string(nonce)))
        .string();
}

std::string segment_path(const std::string& base, std::uint64_t id) {
    const auto path = JournalSegmentLayout::path(base, id);
    assert(path);
    return *path;
}

void write_segment(const std::string& path, std::uint64_t first,
                   std::size_t count, FeedId feed = FeedId{1},
                   bool replace = true) {
    if (replace) std::filesystem::remove(path);
    JournalFileWriter writer(path);
    assert(writer.is_open());
    if (count == 0) return;
    const auto value = events(first, count, feed);
    assert(writer.append(value, first));
}

void append_without_lock(const std::string& path, std::uint64_t first,
                         std::size_t count) {
    const auto frame = JournalBatchCodec::encode(events(first, count), first);
    assert(frame);
    std::ofstream output(path, std::ios::binary | std::ios::app);
    assert(output);
    output.write(reinterpret_cast<const char*>(frame->data()),
                 static_cast<std::streamsize>(frame->size()));
    output.flush();
    assert(output);
}

JournalSegmentDescriptor descriptor(
    const std::string& path, std::uint64_t id, JournalSegmentState state,
    const Sha256::Digest& previous) {
    const auto scan = JournalFileScanner::scan(path);
    assert(scan.status == JournalScanStatus::Complete);
    return {id,
            state,
            scan.committed_bytes,
            scan.event_count,
            scan.first_journal_sequence,
            scan.last_journal_sequence,
            scan.source,
            scan.committed_digest,
            previous};
}

JournalSegmentCatalogIdentity publish_catalog(
    const std::string& base, std::vector<JournalSegmentDescriptor> segments,
    std::uint64_t generation) {
    const auto path = base + ".catalog";
    std::filesystem::remove(path);
    std::filesystem::remove(path + ".tmp");
    assert(JournalSegmentCatalogFile::write(
        path, JournalSegmentCatalog{generation, std::move(segments)}, 2));
    const auto identity = JournalSegmentCatalogFile::restore_identity(path);
    assert(identity);
    return *identity;
}

core::PersistenceManifest manifest_for(
    const JournalSegmentCatalogIdentity& identity,
    std::size_t checkpoint_index) {
    const auto& checkpoint = identity.catalog.segments[checkpoint_index];
    assert(checkpoint.last_journal_sequence && checkpoint.source);
    core::PersistenceManifest manifest;
    manifest.snapshot_journal_sequence = *checkpoint.last_journal_sequence;
    manifest.next_journal_sequence = manifest.snapshot_journal_sequence + 1;
    manifest.journal_committed_bytes = checkpoint.committed_bytes;
    manifest.source = *checkpoint.source;
    manifest.snapshot_artifact_digest = digest(121);
    manifest.journal_prefix_digest = checkpoint.content_digest;
    manifest.segment_catalog = core::SegmentCatalogBinding{
        identity.catalog.generation, checkpoint.segment_id,
        identity.artifact_digest};
    return manifest;
}

void cleanup(const std::string& base) {
    for (std::uint64_t id = 7; id <= 9; ++id) {
        std::filesystem::remove(segment_path(base, id));
    }
    for (const auto& suffix : {".catalog", ".catalog.tmp",
                               ".catalog.bak.1", ".catalog.bak.2"}) {
        std::filesystem::remove(base + suffix);
    }
}

void test_layout_is_canonical_and_bounded() {
    assert(JournalSegmentLayout::path("journal", 0) ==
           "journal.segment.00000000000000000000");
    assert(JournalSegmentLayout::path(
               "journal", std::numeric_limits<std::uint64_t>::max()) ==
           "journal.segment.18446744073709551615");
    assert(!JournalSegmentLayout::path("", 1));
    assert(!JournalSegmentLayout::path(std::string{"bad\0path", 8}, 1));
    assert(!JournalSegmentLayout::path(
        std::string(JournalSegmentLayout::maximum_path_bytes, 'x'), 1));
}

void test_sealed_segments_and_active_extension() {
    const auto base = unique_base("extension");
    cleanup(base);
    const auto first_path = segment_path(base, 7);
    const auto active_path = segment_path(base, 8);
    write_segment(first_path, 100, 2);
    write_segment(active_path, 102, 2);
    const auto first = descriptor(first_path, 7, JournalSegmentState::Sealed,
                                  digest(91));
    const auto active = descriptor(active_path, 8, JournalSegmentState::Active,
                                   first.content_digest);
    const auto identity = publish_catalog(base, {first, active}, 10);
    const auto manifest = manifest_for(identity, 1);

    auto scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(scan && scan.segment_count == 2 && scan.event_count == 4);
    assert(scan.first_journal_sequence == 100 &&
           scan.last_journal_sequence == 103 && !scan.active_segment_extended);

    write_segment(active_path, 104, 2, FeedId{1}, false);
    scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(scan && scan.event_count == 6 &&
           scan.last_journal_sequence == 105 && scan.active_segment_extended);

    std::vector<std::uint64_t> replayed_batches;
    const auto replay = SegmentedJournalScanner::replay(
        manifest, identity, base, [&](const auto& batch) {
            replayed_batches.push_back(batch.first_journal_sequence);
            return true;
        });
    assert(replay && replay.replay_completed &&
           replayed_batches == std::vector<std::uint64_t>({100, 102, 104}));

    const auto rejected = SegmentedJournalScanner::replay(
        manifest, identity, base, [](const auto&) { return false; });
    assert(!rejected &&
           rejected.status == SegmentedJournalStatus::VisitorRejected &&
           rejected.failed_segment_id == 7);

    bool cooperative_writer_blocked = false;
    const auto stable = SegmentedJournalScanner::replay(
        manifest, identity, base, [&](const auto&) {
            if (!cooperative_writer_blocked) {
                JournalFileWriter writer(active_path);
                cooperative_writer_blocked = !writer.is_open();
            }
            return true;
        });
    assert(cooperative_writer_blocked && stable && stable.replay_completed);

    bool mutated = false;
    const auto changed = SegmentedJournalScanner::replay(
        manifest, identity, base, [&](const auto&) {
            if (!mutated) {
                append_without_lock(active_path, 106, 2);
                mutated = true;
            }
            return true;
        });
    assert(mutated && !changed &&
           changed.status == SegmentedJournalStatus::ChangedDuringReplay);
    cleanup(base);
}

void test_empty_active_segment_can_extend_contiguously() {
    const auto base = unique_base("empty");
    cleanup(base);
    const auto sealed_path = segment_path(base, 7);
    const auto active_path = segment_path(base, 8);
    write_segment(sealed_path, 200, 2);
    write_segment(active_path, 0, 0);
    const auto sealed = descriptor(sealed_path, 7,
                                   JournalSegmentState::Sealed, digest(91));
    const auto active = descriptor(active_path, 8,
                                   JournalSegmentState::Active,
                                   sealed.content_digest);
    const auto identity = publish_catalog(base, {sealed, active}, 20);
    const auto manifest = manifest_for(identity, 0);
    auto scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(scan && !scan.active_segment_extended && scan.event_count == 2);

    write_segment(active_path, 202, 2, FeedId{1}, false);
    scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(scan && scan.active_segment_extended && scan.event_count == 4 &&
           scan.last_journal_sequence == 203);
    cleanup(base);
}

void test_missing_limits_and_extension_continuity_fail_closed() {
    const auto base = unique_base("failure");
    cleanup(base);
    const auto sealed_path = segment_path(base, 7);
    const auto active_path = segment_path(base, 8);
    write_segment(sealed_path, 300, 2);
    write_segment(active_path, 0, 0);
    const auto sealed = descriptor(sealed_path, 7,
                                   JournalSegmentState::Sealed, digest(91));
    const auto active = descriptor(active_path, 8,
                                   JournalSegmentState::Active,
                                   sealed.content_digest);
    const auto identity = publish_catalog(base, {sealed, active}, 30);
    const auto manifest = manifest_for(identity, 0);

    SegmentedJournalLimits limits;
    limits.maximum_total_events = 1;
    auto scan = SegmentedJournalScanner::scan(manifest, identity, base, limits);
    assert(!scan && scan.status == SegmentedJournalStatus::LimitExceeded);

    {
        std::ofstream torn(active_path, std::ios::binary | std::ios::app);
        torn.put('x');
    }
    scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(!scan && scan.status == SegmentedJournalStatus::SegmentInvalid &&
           scan.failed_segment_scan.status == JournalScanStatus::IncompleteTail);
    write_segment(active_path, 0, 0);

    write_segment(active_path, 305, 2, FeedId{1}, false);
    scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(!scan &&
           scan.status == SegmentedJournalStatus::ContinuityViolation &&
           scan.failed_segment_id == 8);

    std::filesystem::remove(active_path);
    scan = SegmentedJournalScanner::scan(manifest, identity, base);
    assert(!scan && scan.status == SegmentedJournalStatus::LeaseUnavailable &&
           scan.failed_segment_id == 8);
    cleanup(base);
}

void test_lease_set_rejects_writer_and_duplicate_inode() {
#ifndef _WIN32
    const auto base = unique_base("lease_set");
    cleanup(base);
    const auto sealed_path = segment_path(base, 7);
    const auto active_path = segment_path(base, 8);
    write_segment(sealed_path, 400, 2);
    write_segment(active_path, 402, 2);
    const auto sealed = descriptor(sealed_path, 7,
                                   JournalSegmentState::Sealed, digest(91));
    const auto active = descriptor(active_path, 8,
                                   JournalSegmentState::Active,
                                   sealed.content_digest);
    const auto identity = publish_catalog(base, {sealed, active}, 40);
    const auto manifest = manifest_for(identity, 1);

    {
        JournalFileWriter exclusive(active_path);
        assert(exclusive.is_open());
        const auto unavailable =
            SegmentedJournalScanner::scan(manifest, identity, base);
        assert(!unavailable &&
               unavailable.status ==
                   SegmentedJournalStatus::LeaseUnavailable &&
               unavailable.failed_segment_id == 8);
    }
    assert(SegmentedJournalScanner::scan(manifest, identity, base));

    std::filesystem::remove(active_path);
    std::filesystem::create_hard_link(sealed_path, active_path);
    const auto duplicate =
        SegmentedJournalScanner::scan(manifest, identity, base);
    assert(!duplicate &&
           duplicate.status ==
               SegmentedJournalStatus::DuplicateSegmentFile &&
           duplicate.failed_segment_id == 8);
    cleanup(base);
#endif
}

}  // namespace

int main() {
    test_layout_is_canonical_and_bounded();
    test_sealed_segments_and_active_extension();
    test_empty_active_segment_can_extend_contiguously();
    test_missing_limits_and_extension_continuity_fail_closed();
    test_lease_set_rejects_writer_and_duplicate_inode();
    return 0;
}
