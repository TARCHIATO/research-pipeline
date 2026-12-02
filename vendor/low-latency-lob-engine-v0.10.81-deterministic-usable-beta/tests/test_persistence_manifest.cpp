#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/PersistenceManifest.h"

namespace {

std::filesystem::path path_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    return std::filesystem::temp_directory_path() /
           (std::string("lob_manifest_") + suffix + "_" +
            std::to_string(pid));
}

void remove_artifacts(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".tmp");
    std::filesystem::remove(path.string() + ".bak.1");
    std::filesystem::remove(path.string() + ".bak.2");
}

core::PersistenceManifest manifest(std::uint64_t sequence,
                                   std::uint8_t seed) {
    const auto session = lob::domain::SessionId::from_text("MANIFEST01");
    assert(session);
    core::PersistenceManifest value;
    value.snapshot_journal_sequence = sequence;
    value.next_journal_sequence = sequence + 1;
    value.journal_committed_bytes = 1024 + sequence;
    value.source = {lob::domain::FeedId{3}, lob::domain::ChannelId{7},
                    *session, lob::domain::TradingDay{20260822}};
    for (std::size_t index = 0;
         index < value.snapshot_artifact_digest.size(); ++index) {
        value.snapshot_artifact_digest[index] =
            static_cast<std::uint8_t>(seed + index);
        value.journal_prefix_digest[index] =
            static_cast<std::uint8_t>(seed + 2 * index);
    }
    return value;
}

core::PersistenceManifest segmented_manifest(std::uint64_t sequence,
                                             std::uint8_t seed) {
    auto value = manifest(sequence, seed);
    core::SegmentCatalogBinding binding;
    binding.generation = 17;
    binding.checkpoint_segment_id = 9;
    for (std::size_t index = 0; index < binding.artifact_digest.size(); ++index) {
        binding.artifact_digest[index] =
            static_cast<std::uint8_t>(seed + 3 * index + 1);
    }
    value.segment_catalog = binding;
    return value;
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    assert(input);
    const auto size = input.tellg();
    assert(size >= 0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    assert(input);
    return bytes;
}

void write_bytes(const std::filesystem::path& path,
                 const std::vector<std::uint8_t>& bytes,
                 std::size_t count) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    assert(output);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(count));
    output.close();
    assert(output);
}

void test_round_trip_and_retention() {
    const auto path = path_for("roundtrip");
    remove_artifacts(path);
    const auto first = manifest(9, 11);
    const auto second = manifest(12, 41);
    assert(core::PersistenceManifestFile::write(path.string(), first, 2));
    assert(core::PersistenceManifestFile::restore(path.string()) == first);
    assert(core::PersistenceManifestFile::write(path.string(), second, 2));
    assert(core::PersistenceManifestFile::restore(path.string()) == second);
    assert(core::PersistenceManifestFile::restore(path.string() + ".bak.1") ==
           first);
    assert(read_bytes(path).size() == core::PersistenceManifestFile::file_size);
    remove_artifacts(path);
}

void test_segmented_round_trip_corruption_and_truncation() {
    const auto path = path_for("segmented");
    remove_artifacts(path);
    const auto expected = segmented_manifest(31, 19);
    assert(core::PersistenceManifestFile::write(path.string(), expected, 2));
    assert(core::PersistenceManifestFile::restore(path.string()) == expected);
    const auto canonical = read_bytes(path);
    assert(canonical.size() ==
           core::PersistenceManifestFile::segmented_file_size);

    for (std::size_t index = 0; index < canonical.size(); ++index) {
        auto corrupt = canonical;
        corrupt[index] ^= 0x80;
        write_bytes(path, corrupt, corrupt.size());
        assert(!core::PersistenceManifestFile::restore(path.string()));
    }
    for (std::size_t size = 0; size < canonical.size(); ++size) {
        write_bytes(path, canonical, size);
        assert(!core::PersistenceManifestFile::restore(path.string()));
    }
    write_bytes(path, canonical, canonical.size());
    assert(core::PersistenceManifestFile::restore(path.string()) == expected);
    remove_artifacts(path);
}

void test_every_byte_corruption_and_truncation_fail_closed() {
    const auto path = path_for("corruption");
    remove_artifacts(path);
    const auto expected = manifest(21, 73);
    assert(core::PersistenceManifestFile::write(path.string(), expected, 2));
    const auto canonical = read_bytes(path);
    assert(canonical.size() == core::PersistenceManifestFile::file_size);

    for (std::size_t index = 0; index < canonical.size(); ++index) {
        auto corrupt = canonical;
        corrupt[index] ^= 0x80;
        write_bytes(path, corrupt, corrupt.size());
        assert(!core::PersistenceManifestFile::restore(path.string()));
    }
    for (std::size_t size = 0; size < canonical.size(); ++size) {
        write_bytes(path, canonical, size);
        assert(!core::PersistenceManifestFile::restore(path.string()));
    }
    write_bytes(path, canonical, canonical.size());
    assert(core::PersistenceManifestFile::restore(path.string()) == expected);
    remove_artifacts(path);
}

void test_invalid_authority_is_not_published() {
    const auto path = path_for("invalid");
    remove_artifacts(path);
    auto invalid = manifest(4, 7);
    invalid.next_journal_sequence = 99;
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    invalid = manifest(4, 7);
    invalid.journal_committed_bytes = 0;
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    invalid.snapshot_journal_sequence =
        std::numeric_limits<std::uint64_t>::max();
    invalid.next_journal_sequence = 0;
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    invalid = segmented_manifest(4, 7);
    invalid.segment_catalog->artifact_digest = {};
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    invalid = segmented_manifest(4, 7);
    invalid.snapshot_artifact_digest = {};
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    invalid = segmented_manifest(4, 7);
    invalid.journal_prefix_digest = {};
    assert(!core::PersistenceManifestFile::write(path.string(), invalid));
    assert(!std::filesystem::exists(path));
}

}  // namespace

int main() {
    test_round_trip_and_retention();
    test_segmented_round_trip_corruption_and_truncation();
    test_every_byte_corruption_and_truncation_fail_closed();
    test_invalid_authority_is_not_published();
    std::cout << "Persistence manifest tests passed\n";
    return 0;
}
