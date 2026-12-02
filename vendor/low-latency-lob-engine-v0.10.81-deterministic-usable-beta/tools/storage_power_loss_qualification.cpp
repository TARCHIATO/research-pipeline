#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#endif

#include "core/SegmentedEventCommitter.h"
#include "core/SegmentedReclamationPlan.h"
#include "utils/Sha256.h"

namespace {

using core::SegmentedJournalEventCommitter;
using core::SegmentedReclamationDisposition;
using core::SegmentedReclamationPlanner;
using core::SegmentedReclamationRecord;
using core::SegmentedRuntimeHandoff;
using lob::utils::Sha256;

enum class CutBoundary : std::uint8_t {
  AfterUnlink = 1,
  AfterDirectorySync = 2
};

constexpr std::array<std::uint8_t, 8> magic{'L', 'O', 'B', 'P',
                                            'W', 'R', '1', 0};
constexpr std::uint32_t format_version = 1;
constexpr std::size_t prefix_size = 136;
constexpr std::size_t record_size = prefix_size + Sha256::Digest{}.size();

struct Record final {
  CutBoundary boundary = CutBoundary::AfterUnlink;
  std::uint64_t candidate_id = 0;
  std::uint64_t candidate_bytes = 0;
  std::uint64_t journal_sequence = 0;
  core::StateDigest state_digest{};
  Sha256::Digest path_binding{};
  Sha256::Digest boot_identity{};
};

struct Paths final {
  std::string snapshot;
  std::string catalog;
  std::string manifest;
  std::string journal_base;
};

void append_u32(std::vector<std::uint8_t> &output, std::uint32_t value) {
  for (unsigned shift = 0; shift < 32; shift += 8)
    output.push_back(static_cast<std::uint8_t>(value >> shift));
}

void append_u64(std::vector<std::uint8_t> &output, std::uint64_t value) {
  for (unsigned shift = 0; shift < 64; shift += 8)
    output.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint32_t read_u32(std::span<const std::uint8_t> input,
                       std::size_t offset) {
  std::uint32_t value = 0;
  for (unsigned index = 0; index < 4; ++index)
    value |= static_cast<std::uint32_t>(input[offset + index]) << (index * 8);
  return value;
}

std::uint64_t read_u64(std::span<const std::uint8_t> input,
                       std::size_t offset) {
  std::uint64_t value = 0;
  for (unsigned index = 0; index < 8; ++index)
    value |= static_cast<std::uint64_t>(input[offset + index]) << (index * 8);
  return value;
}

Sha256::Digest digest(std::span<const std::uint8_t> bytes) noexcept {
  Sha256 hash;
  hash.update(bytes.data(), bytes.size());
  return hash.finish();
}

std::optional<std::string> normalized(const std::string &path) {
  std::error_code error;
  auto absolute = std::filesystem::absolute(path, error);
  if (error || path.empty() || path.find('\0') != std::string::npos)
    return std::nullopt;
  auto value = absolute.lexically_normal().string();
  return value.size() < core::journal::JournalSegmentLayout::maximum_path_bytes
             ? std::optional<std::string>{std::move(value)}
             : std::nullopt;
}

std::optional<Sha256::Digest> bind_paths(const Paths &paths) {
  Sha256 hash;
  for (const auto *path : {&paths.snapshot, &paths.catalog, &paths.manifest,
                           &paths.journal_base}) {
    const auto value = normalized(*path);
    if (!value)
      return std::nullopt;
    std::array<std::uint8_t, 8> size{};
    const auto length = static_cast<std::uint64_t>(value->size());
    for (unsigned index = 0; index < size.size(); ++index)
      size[index] = static_cast<std::uint8_t>(length >> (index * 8));
    hash.update(size.data(), size.size());
    hash.update(value->data(), value->size());
  }
  return hash.finish();
}

std::optional<Sha256::Digest> boot_identity() {
#if defined(__linux__)
  std::ifstream input("/proc/sys/kernel/random/boot_id");
  std::string value;
  if (!std::getline(input, value) || value.empty())
    return std::nullopt;
  return digest(std::span<const std::uint8_t>{
      reinterpret_cast<const std::uint8_t *>(value.data()), value.size()});
#elif defined(__APPLE__)
  timeval started{};
  std::size_t size = sizeof(started);
  if (::sysctlbyname("kern.boottime", &started, &size, nullptr, 0) == 0 &&
      size == sizeof(started)) {
    return digest(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t *>(&started), sizeof(started)});
  }
  struct stat marker{};
  if (::stat("/var/run/com.apple.logind.didRunThisBoot", &marker) != 0)
    return std::nullopt;
  const std::array<std::uint64_t, 4> identity{
      static_cast<std::uint64_t>(marker.st_dev),
      static_cast<std::uint64_t>(marker.st_ino),
      static_cast<std::uint64_t>(marker.st_birthtimespec.tv_sec),
      static_cast<std::uint64_t>(marker.st_birthtimespec.tv_nsec),
  };
  return digest(std::span<const std::uint8_t>{
      reinterpret_cast<const std::uint8_t *>(identity.data()),
      sizeof(identity)});
#else
  return std::nullopt;
#endif
}

std::vector<std::uint8_t> encode(const Record &record) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(record_size);
  bytes.insert(bytes.end(), magic.begin(), magic.end());
  append_u32(bytes, format_version);
  bytes.push_back(static_cast<std::uint8_t>(record.boundary));
  bytes.insert(bytes.end(), 3, 0);
  append_u64(bytes, record.candidate_id);
  append_u64(bytes, record.candidate_bytes);
  append_u64(bytes, record.journal_sequence);
  bytes.insert(bytes.end(), record.state_digest.bytes.begin(),
               record.state_digest.bytes.end());
  bytes.insert(bytes.end(), record.path_binding.begin(),
               record.path_binding.end());
  bytes.insert(bytes.end(), record.boot_identity.begin(),
               record.boot_identity.end());
  const auto checksum = digest(bytes);
  bytes.insert(bytes.end(), checksum.begin(), checksum.end());
  return bytes;
}

std::optional<Record> decode(const std::vector<std::uint8_t> &bytes) {
  Sha256::Digest stored_checksum{};
  if (bytes.size() != record_size)
    return std::nullopt;
  std::copy_n(bytes.begin() + prefix_size, stored_checksum.size(),
              stored_checksum.begin());
  if (!std::equal(magic.begin(), magic.end(), bytes.begin()) ||
      read_u32(bytes, 8) != format_version || bytes[13] != 0 ||
      bytes[14] != 0 || bytes[15] != 0 ||
      digest(std::span<const std::uint8_t>{bytes}.first(prefix_size)) !=
          stored_checksum ||
      bytes[12] < static_cast<std::uint8_t>(CutBoundary::AfterUnlink) ||
      bytes[12] > static_cast<std::uint8_t>(CutBoundary::AfterDirectorySync))
    return std::nullopt;
  Record record;
  record.boundary = static_cast<CutBoundary>(bytes[12]);
  record.candidate_id = read_u64(bytes, 16);
  record.candidate_bytes = read_u64(bytes, 24);
  record.journal_sequence = read_u64(bytes, 32);
  std::copy_n(bytes.begin() + 40, record.state_digest.bytes.size(),
              record.state_digest.bytes.begin());
  std::copy_n(bytes.begin() + 72, record.path_binding.size(),
              record.path_binding.begin());
  std::copy_n(bytes.begin() + 104, record.boot_identity.size(),
              record.boot_identity.begin());
  return record;
}

#ifndef _WIN32
bool write_record(const std::string &path,
                  std::span<const std::uint8_t> bytes) noexcept {
  const int fd =
      ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (fd < 0)
    return false;
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const auto written =
        ::write(fd, bytes.data() + offset, bytes.size() - offset);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      break;
    offset += static_cast<std::size_t>(written);
  }
  const bool file_ok = offset == bytes.size() && ::fsync(fd) == 0;
  const bool file_closed = ::close(fd) == 0;
  const auto parent = std::filesystem::path(path).parent_path();
  const auto directory = parent.empty() ? std::string{"."} : parent.string();
  const int directory_fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
  const bool directory_ok = directory_fd >= 0 && ::fsync(directory_fd) == 0;
  const bool directory_closed = directory_fd >= 0 && ::close(directory_fd) == 0;
  return file_ok && file_closed && directory_ok && directory_closed;
}
#endif

std::optional<Record> read_record(const std::string &path) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input || input.tellg() != static_cast<std::streamoff>(record_size))
    return std::nullopt;
  std::vector<std::uint8_t> bytes(record_size);
  input.seekg(0);
  input.read(reinterpret_cast<char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  return input ? decode(bytes) : std::nullopt;
}

core::CompleteSnapshotLimits snapshot_limits() {
  core::CompleteSnapshotLimits limits;
  limits.participant_position_capacity = 1U << 20;
  limits.match_capacity = 1U << 20;
  return limits;
}

core::SegmentedRuntimeHandoffResult restore(const Paths &paths) {
  const std::array manifests{paths.manifest};
  const std::array snapshots{paths.snapshot};
  const std::array catalogs{paths.catalog};
  return SegmentedRuntimeHandoff::restore(
      manifests, snapshots, catalogs, paths.journal_base, snapshot_limits());
}

const SegmentedReclamationRecord *
oldest(const core::SegmentedReclamationPlanResult &plan) {
  const auto found = std::find_if(
      plan.segments.begin(), plan.segments.end(), [](const auto &candidate) {
        return candidate.disposition ==
               SegmentedReclamationDisposition::Reclaimable;
      });
  return found == plan.segments.end() ? nullptr : &*found;
}

std::optional<CutBoundary> parse_boundary(const std::string &value) {
  if (value == "after-unlink")
    return CutBoundary::AfterUnlink;
  if (value == "after-directory-sync")
    return CutBoundary::AfterDirectorySync;
  return std::nullopt;
}

int fail(const char *stage) {
  std::cerr << "lob-storage-qualify: " << stage << " failed\n";
  return 1;
}

int prepare(const std::string &record_path, CutBoundary boundary,
            const Paths &paths) {
  const auto binding = bind_paths(paths);
  const auto boot = boot_identity();
  const auto normalized_record = normalized(record_path);
  if (!binding || !normalized_record)
    return fail("path_binding");
  if (!boot)
    return fail("boot_identity");
  auto handoff = restore(paths);
  if (!handoff || !handoff.authority.restart.state)
    return fail("handoff");
  const auto state = handoff.authority.restart.state->state_digest;
  const auto sequence = handoff.authority.restart.state->last_journal_sequence;
  SegmentedJournalEventCommitter committer(std::move(handoff));
  const auto plan = SegmentedReclamationPlanner::plan(
      committer, paths.catalog, paths.manifest, paths.journal_base);
  const auto *candidate = plan ? oldest(plan) : nullptr;
  if (candidate == nullptr) {
    std::cerr << "lob-storage-qualify: plan_status="
              << static_cast<unsigned>(plan.status)
              << " candidate=" << (candidate != nullptr) << '\n';
    return fail("reclamation_plan");
  }
  for (const auto *protected_path :
       {&paths.snapshot, &paths.catalog, &paths.manifest, &candidate->path}) {
    const auto protected_normalized = normalized(*protected_path);
    if (!protected_normalized || *protected_normalized == *normalized_record)
      return fail("record_path_isolation");
  }
  const Record record{boundary,
                      candidate->segment_id,
                      candidate->observed_bytes,
                      sequence,
                      state,
                      *binding,
                      *boot};
#ifndef _WIN32
  if (!write_record(record_path, encode(record)))
    return fail("record_sync");
  std::cout << "{\"status\":\"prepared\",\"candidate_id\":"
            << record.candidate_id << "}\n";
  return 0;
#else
  (void)record;
  return fail("unsupported_platform");
#endif
}

int verify(const std::string &record_path, const Paths &paths) {
  const auto record = read_record(record_path);
  const auto binding = bind_paths(paths);
  const auto boot = boot_identity();
  if (!record)
    return fail("record_decode");
  if (!binding || *binding != record->path_binding)
    return fail("path_binding");
  if (!boot)
    return fail("boot_identity");
  if (*boot == record->boot_identity) {
    std::cerr << "lob-storage-qualify: same boot session; no reboot evidence\n";
    return 2;
  }
  auto handoff = restore(paths);
  if (!handoff || !handoff.authority.restart.state)
    return fail("handoff");
  if (handoff.authority.restart.state->last_journal_sequence !=
          record->journal_sequence ||
      handoff.authority.restart.state->state_digest != record->state_digest)
    return fail("authority_identity");
  const auto candidate_path = core::journal::JournalSegmentLayout::path(
      paths.journal_base, record->candidate_id);
  if (!candidate_path)
    return fail("candidate_path");
  std::error_code error;
  const auto status = std::filesystem::symlink_status(*candidate_path, error);
  const bool absent = !error && !std::filesystem::exists(status);
  bool present_valid = false;
  if (!error && std::filesystem::is_regular_file(status)) {
    const auto bytes = std::filesystem::file_size(*candidate_path, error);
    present_valid = !error && bytes == record->candidate_bytes;
  }
  if ((!absent && !present_valid) ||
      (record->boundary == CutBoundary::AfterDirectorySync && !absent))
    return fail("candidate_outcome");
  std::cout << "{\"status\":\"verified\",\"candidate\":\""
            << (absent ? "absent" : "present") << "\"}\n";
  return 0;
}

int usage() {
  std::cerr << "Usage:\n"
            << "  lob-storage-qualify prepare <record> "
               "<after-unlink|after-directory-sync> <snapshot> <catalog> "
               "<manifest> <journal-base>\n"
            << "  lob-storage-qualify verify <record> <snapshot> <catalog> "
               "<manifest> <journal-base>\n";
  return 64;
}

} // namespace

int main(int argc, char **argv) {
  try {
    if (argc == 8 && std::string{argv[1]} == "prepare") {
      const auto boundary = parse_boundary(argv[3]);
      return boundary ? prepare(argv[2], *boundary,
                                {argv[4], argv[5], argv[6], argv[7]})
                      : usage();
    }
    if (argc == 7 && std::string{argv[1]} == "verify")
      return verify(argv[2], {argv[3], argv[4], argv[5], argv[6]});
    return usage();
  } catch (const std::exception &error) {
    std::cerr << "lob-storage-qualify: " << error.what() << '\n';
    return 1;
  }
}
