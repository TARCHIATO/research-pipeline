#pragma once
#include "research/native_archive_result.hpp"
#include <streambuf>
namespace research::native_trace {
using Case = native_campaign::Case;
using Digest = provenance::Digest;
inline constexpr std::uint64_t export_max_bytes = 8388608, retained_max_bytes = 134217728,
                               raw_max_bytes = 67108864;
inline constexpr std::size_t receipt_bytes = 425;
inline constexpr std::uint64_t traced_campaign_bound =
    native_execution::archived_campaign_bound + retained_max_bytes + export_max_bytes;
static_assert(traced_campaign_bound < 2147483648ULL);
inline constexpr std::array<std::string_view, 3> filenames{"timeline.csv.gz", "points.csv.gz",
                                                           "coverage.bin.gz"};
inline constexpr std::string_view format_contract =
    "RPNATIVETRACEFORMAT067\nfamily_output059_no_header_timeline_points_score_only_precision17_"
    "classic_locale coverage064_368bytes_per_score_quote "
    "gzip_single_member_mtime0_level6_no_raw_spool\n";
struct StreamInfo final {
    std::uint64_t compressed{}, raw{};
    Digest compressed_sha{}, raw_sha{};
};
struct Receipt final {
    Case id{};
    Digest case_result{}, source{}, build{}, format{};
    std::array<StreamInfo, 3> streams{};
};
inline std::string directory_name(Case c, bool pending = false) {
    return native_execution::wal_name(c) + (pending ? ".pending" : ".trace");
}
inline std::uint64_t physical_bytes(const Receipt& r) {
    std::uint64_t n = receipt_bytes;
    for (auto& s : r.streams)
        n += s.compressed;
    return n;
}
inline std::string encode_receipt(const Receipt& r) {
    using namespace native_execution;
    std::string b = "RPTC067\n";
    detail::put(b, 1, 4);
    detail::put(b, static_cast<unsigned>(r.id.cohort), 1);
    for (auto n : {r.id.family, r.id.ordinal, r.id.candidate})
        detail::put(b, n, 4);
    for (auto h : {r.case_result, r.source, r.build, r.format})
        detail::hash(b, h);
    for (const auto& s : r.streams) {
        detail::put(b, s.compressed, 8);
        detail::put(b, s.raw, 8);
        detail::hash(b, s.compressed_sha);
        detail::hash(b, s.raw_sha);
    }
    detail::hash(b, provenance::sha256(b));
    return b;
}
inline Receipt decode_receipt(std::string_view b) {
    using namespace native_execution;
    if (b.size() != receipt_bytes || !b.starts_with("RPTC067\n"))
        throw std::invalid_argument("trace067 receipt size");
    std::size_t at = 8;
    if (detail::get(b, at, 4) != 1)
        throw std::invalid_argument("trace067 schema");
    Receipt r{};
    r.id.cohort = static_cast<native_design::Cohort>(detail::get(b, at, 1));
    r.id.family = static_cast<std::uint32_t>(detail::get(b, at, 4));
    r.id.ordinal = static_cast<std::uint32_t>(detail::get(b, at, 4));
    r.id.candidate = static_cast<std::uint32_t>(detail::get(b, at, 4));
    for (auto* h : {&r.case_result, &r.source, &r.build, &r.format})
        *h = detail::hash(b, at);
    std::uint64_t raw{};
    for (auto& s : r.streams) {
        s.compressed = detail::get(b, at, 8);
        s.raw = detail::get(b, at, 8);
        s.compressed_sha = detail::hash(b, at);
        s.raw_sha = detail::hash(b, at);
        if (s.compressed < 20 || s.compressed > export_max_bytes || s.raw > raw_max_bytes)
            throw std::invalid_argument("trace067 stream bound");
        raw += s.raw;
    }
    if (!native_campaign::valid(r.id) || r.id.cohort == native_design::Cohort::train ||
        raw > raw_max_bytes || physical_bytes(r) > export_max_bytes ||
        r.format != provenance::sha256(format_contract) || encode_receipt(r) != b)
        throw std::invalid_argument("trace067 receipt binding");
    return r;
}
using Poll = void (*)(void*, std::uint64_t planned);
struct WriteBudget final {
    std::uint64_t raw{}, compressed{};
    std::uint64_t raw_limit{raw_max_bytes}, compressed_limit{export_max_bytes - receipt_bytes};
};
class GzipBuffer final : public std::streambuf {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int_type overflow(int_type ch = traits_type::eof()) override;
    std::streamsize xsputn(const char*, std::streamsize) override;
    int sync() override;

  public:
    GzipBuffer(const std::filesystem::path&, WriteBudget&, Poll = nullptr, void* = nullptr);
    ~GzipBuffer();
    [[nodiscard]] StreamInfo finish();
    [[nodiscard]] bool failed() const noexcept;
};
void verify_stream(const std::filesystem::path&, const StreamInfo&);
void inspect_export(const std::filesystem::path&, const Receipt&);
class Exporter;
class SealedTrace final {
    std::string bytes_;
    explicit SealedTrace(std::string b) : bytes_(std::move(b)) {}
    friend class Exporter;

  public:
    [[nodiscard]] std::string_view bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] Receipt view() const {
        return decode_receipt(bytes_);
    }
};
} // namespace research::native_trace
