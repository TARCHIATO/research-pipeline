#pragma once
#include "research/native_wal_result.hpp"
namespace research::native_execution {
inline constexpr std::uint64_t archive_max_bytes = 1048576;
inline constexpr std::uint64_t archive_result_max_bytes = 32984;
inline constexpr std::uint64_t archived_campaign_bound =
    15ULL * 16777216 + 904ULL * (archive_max_bytes + archive_result_max_bytes) + 197 +
    2000ULL * 130 + 205 + 4392ULL * 109 + wal_max_bytes + archive_max_bytes + 512;
static_assert(archived_campaign_bound < 2147483648ULL);
struct ArchiveInfo final {
    Digest hash{};
    std::uint64_t bytes{};
};
struct ArchiveResult final {
    WalResult durable;
    ArchiveInfo archive;
    std::string_view inner;
};
inline std::string archive_name(Case c) {
    return wal_name(c) + ".z";
}
inline std::string encode_archive_result(std::string_view inner, ArchiveInfo a) {
    std::string b = "RPWZ066\n";
    detail::put(b, 1, 4);
    detail::put(b, a.bytes, 8);
    detail::hash(b, a.hash);
    detail::put(b, inner.size(), 4);
    b.append(inner);
    detail::hash(b, provenance::sha256(b));
    return b;
}
inline ArchiveResult decode_archive_result(std::string_view b) {
    if (b.size() < 733 || b.size() > archive_result_max_bytes || !b.starts_with("RPWZ066\n"))
        throw std::invalid_argument("archive066 envelope");
    std::size_t at = 8;
    if (detail::get(b, at, 4) != 1)
        throw std::invalid_argument("archive066 schema");
    ArchiveInfo a{};
    a.bytes = detail::get(b, at, 8);
    a.hash = detail::hash(b, at);
    auto n = detail::get(b, at, 4);
    if (at + n + 32 != b.size() || a.bytes < 92 || a.bytes > archive_max_bytes ||
        a.hash == Digest{})
        throw std::invalid_argument("archive066 fields");
    auto inner = b.substr(at, n);
    auto w = decode_wal_result(inner);
    if (encode_archive_result(inner, a) != b)
        throw std::invalid_argument("archive066 checksum");
    return {w, a, inner};
}
using ArchivePoll = void (*)(void*, std::uint64_t planned);
class ArchiveReader final : public native_actor_journal::ClosedInput {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    ArchiveReader(const std::filesystem::path&, WalInfo, ArchiveInfo, ArchivePoll = nullptr,
                  void* = nullptr);
    ~ArchiveReader();
    [[nodiscard]] std::uint64_t size() const noexcept override;
    void read(std::span<std::byte>, std::uint64_t) override;
    void finish() override;
};
[[nodiscard]] ArchiveInfo compress_wal(const std::filesystem::path& raw,
                                       const std::filesystem::path& target, WalInfo,
                                       ArchivePoll = nullptr, void* = nullptr);
void inspect_archive(const std::filesystem::path&, const ArchiveResult&, ArchivePoll = nullptr,
                     void* = nullptr);
[[nodiscard]] const char* archive_compiled_version() noexcept;
[[nodiscard]] const char* archive_runtime_version() noexcept;
class ArchiveExecutor;
class ArchivedOutcome final {
    std::string bytes_;
    explicit ArchivedOutcome(std::string b) : bytes_(std::move(b)) {}
    friend class ArchiveExecutor;

  public:
    [[nodiscard]] std::string_view bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] ArchiveResult view() const {
        return decode_archive_result(bytes_);
    }
};
} // namespace research::native_execution
