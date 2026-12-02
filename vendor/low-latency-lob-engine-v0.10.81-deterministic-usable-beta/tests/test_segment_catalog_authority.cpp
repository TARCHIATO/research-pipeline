#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/SegmentCatalogAuthority.h"

namespace {

using core::journal::JournalSegmentCatalog;
using core::journal::JournalSegmentCatalogFile;
using core::journal::JournalSegmentCatalogIdentity;
using core::journal::JournalSegmentDescriptor;
using core::journal::JournalSegmentState;
using lob::domain::ChannelId;
using lob::domain::FeedId;
using lob::domain::SessionId;
using lob::domain::SourceIdentity;
using lob::domain::TradingDay;
using lob::utils::Sha256;

SourceIdentity source(FeedId feed = FeedId{1}) {
    const auto session = SessionId::from_text("SEGAUTH001");
    assert(session);
    return {feed, ChannelId{4}, *session, TradingDay{20260822}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index) {
        value[index] = static_cast<std::uint8_t>(seed + index);
    }
    return value;
}

JournalSegmentDescriptor populated(
    std::uint64_t id, JournalSegmentState state, std::uint64_t first,
    std::uint64_t count, const Sha256::Digest& content,
    const Sha256::Digest& previous) {
    return {id, state, 1000 + count, count, first, first + count - 1,
            source(), content, previous};
}

JournalSegmentCatalog catalog(std::uint64_t generation,
                              bool final_empty = false,
                              bool post_checkpoint_events = false) {
    const auto anchor = digest(91);
    const auto first = digest(1);
    const auto second = digest(33);
    std::vector<JournalSegmentDescriptor> segments{
        populated(7, JournalSegmentState::Sealed, 100, 10, first, anchor),
        populated(8,
                  final_empty || post_checkpoint_events
                      ? JournalSegmentState::Sealed
                      : JournalSegmentState::Active,
                  110, 5, second, first)};
    if (post_checkpoint_events) {
        segments.push_back(populated(9, JournalSegmentState::Active, 115, 2,
                                     digest(65), second));
    } else if (final_empty) {
        segments.push_back(JournalSegmentDescriptor{
            9, JournalSegmentState::Active, 0, 0, std::nullopt, std::nullopt,
            std::nullopt, Sha256{}.finish(), second});
    }
    return {generation, std::move(segments)};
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
           (std::string("lob_segment_authority_") + suffix + "_" +
            std::to_string(pid) + "_" + std::to_string(nonce));
}

void remove_artifacts(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".tmp");
    std::filesystem::remove(path.string() + ".bak.1");
    std::filesystem::remove(path.string() + ".bak.2");
}

JournalSegmentCatalogIdentity publish(
    const std::filesystem::path& path, const JournalSegmentCatalog& value) {
    remove_artifacts(path);
    assert(JournalSegmentCatalogFile::write(path.string(), value, 2));
    const auto identity =
        JournalSegmentCatalogFile::restore_identity(path.string());
    assert(identity && identity->catalog == value);
    return *identity;
}

core::PersistenceManifest manifest_for(
    const JournalSegmentCatalogIdentity& identity,
    std::size_t checkpoint_index = 1) {
    const auto& checkpoint = identity.catalog.segments[checkpoint_index];
    assert(checkpoint.last_journal_sequence && checkpoint.source);
    core::PersistenceManifest value;
    value.snapshot_journal_sequence = *checkpoint.last_journal_sequence;
    value.next_journal_sequence = value.snapshot_journal_sequence + 1;
    value.journal_committed_bytes = checkpoint.committed_bytes;
    value.source = *checkpoint.source;
    value.snapshot_artifact_digest = digest(121);
    value.journal_prefix_digest = checkpoint.content_digest;
    value.segment_catalog = core::SegmentCatalogBinding{
        identity.catalog.generation, checkpoint.segment_id,
        identity.artifact_digest};
    return value;
}

void test_exact_binding_and_empty_active_success() {
    const auto active_path = path_for("active");
    const auto active = publish(active_path, catalog(10));
    assert(core::manifest_authorizes_segment_catalog(
        manifest_for(active), active));

    const auto empty_path = path_for("empty");
    const auto empty = publish(empty_path, catalog(11, true));
    assert(core::manifest_authorizes_segment_catalog(
        manifest_for(empty), empty));
    remove_artifacts(active_path);
    remove_artifacts(empty_path);
}

void test_every_authority_mismatch_fails_closed() {
    const auto path = path_for("mismatch");
    const auto identity = publish(path, catalog(20));
    const auto expected = manifest_for(identity);
    const auto rejected = [&](core::PersistenceManifest value) {
        assert(!core::manifest_authorizes_segment_catalog(value, identity));
    };

    auto value = expected;
    value.segment_catalog.reset();
    rejected(value);
    value = expected;
    ++value.segment_catalog->generation;
    rejected(value);
    value = expected;
    value.segment_catalog->artifact_digest[0] ^= 1;
    rejected(value);
    value = expected;
    ++value.segment_catalog->checkpoint_segment_id;
    rejected(value);
    value = expected;
    --value.snapshot_journal_sequence;
    rejected(value);
    value = expected;
    ++value.next_journal_sequence;
    rejected(value);
    value = expected;
    ++value.journal_committed_bytes;
    rejected(value);
    value = expected;
    value.source = source(FeedId{9});
    rejected(value);
    value = expected;
    value.journal_prefix_digest[0] ^= 1;
    rejected(value);
    value = expected;
    value.snapshot_artifact_digest = {};
    rejected(value);

    auto altered_identity = identity;
    altered_identity.artifact_digest[0] ^= 1;
    assert(!core::manifest_authorizes_segment_catalog(expected,
                                                       altered_identity));
    remove_artifacts(path);
}

void test_post_checkpoint_nonempty_segment_is_not_authorized() {
    const auto path = path_for("future");
    const auto identity = publish(path, catalog(30, false, true));
    assert(!core::manifest_authorizes_segment_catalog(
        manifest_for(identity), identity));
    remove_artifacts(path);
}

void test_retained_selection_uses_exact_digest() {
    const auto primary_path = path_for("primary");
    const auto retained_path = path_for("retained");
    const auto manifest_path = path_for("manifest");
    const auto primary = publish(primary_path, catalog(41));
    const auto retained = publish(retained_path, catalog(40));
    const auto manifest = manifest_for(retained);
    remove_artifacts(manifest_path);
    assert(core::PersistenceManifestFile::write(
        manifest_path.string(), manifest, 2));
    const auto restored_manifest =
        core::PersistenceManifestFile::restore(manifest_path.string());
    assert(restored_manifest == manifest);
    const std::vector<std::string> candidates{
        primary_path.string(), retained_path.string()};
    const auto selected =
        core::SegmentCatalogAuthority::select(*restored_manifest, candidates);
    assert(selected && selected->path == retained_path.string());
    assert(selected->identity == retained);
    assert(selected->identity != primary);

    auto mismatched = manifest;
    mismatched.segment_catalog->artifact_digest[0] ^= 1;
    assert(!core::SegmentCatalogAuthority::select(mismatched, candidates));
    const std::vector<std::string> empty;
    assert(!core::SegmentCatalogAuthority::select(manifest, empty));
    std::vector<std::string> excessive(
        core::SegmentCatalogAuthority::maximum_candidates + 1,
        retained_path.string());
    assert(!core::SegmentCatalogAuthority::select(manifest, excessive));
    remove_artifacts(primary_path);
    remove_artifacts(retained_path);
    remove_artifacts(manifest_path);
}

}  // namespace

int main() {
    test_exact_binding_and_empty_active_success();
    test_every_authority_mismatch_fails_closed();
    test_post_checkpoint_nonempty_segment_is_not_authorized();
    test_retained_selection_uses_exact_digest();
    return 0;
}
