#include "research/native_trace_recovery.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research::native_trace::recovery_detail {
namespace {
[[noreturn]] void bad() {
    throw JournalError(JournalFailure::corrupt, "trace068 recovery inventory/binding/IO");
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            bad();
}
void directory(const std::filesystem::path& p) {
    int fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        bad();
    try {
        sync(fd);
        ::close(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
}
FileInfo inspect_file(const std::filesystem::path& p, std::string* receipt) {
    int fd = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        bad();
    try {
        struct stat s{};
        if (::fstat(fd, &s) != 0 || !S_ISREG(s.st_mode) || s.st_size < 0 || s.st_nlink != 1 ||
            s.st_uid != ::getuid() || (s.st_mode & 0777) != 0600 ||
            ::flock(fd, LOCK_SH | LOCK_NB) != 0)
            bad();
        FileInfo info{p.filename().string(), static_cast<std::uint64_t>(s.st_size), {}};
        if (info.bytes > export_max_bytes || (receipt && info.bytes > receipt_bytes))
            bad();
        provenance::Sha256 hash;
        std::array<std::uint8_t, 16384> buffer{};
        std::uint64_t at{};
        while (at < info.bytes) {
            auto need =
                static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), info.bytes - at));
            auto got = ::read(fd, buffer.data(), need);
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            auto n = static_cast<std::size_t>(got);
            if (hash.update(std::span(buffer).first(n)) != Status::ok)
                bad();
            if (receipt)
                receipt->append(reinterpret_cast<const char*>(buffer.data()), n);
            at += n;
        }
        std::uint8_t extra{};
        if (::read(fd, &extra, 1) != 0)
            bad();
        info.hash = hash.finish();
        ::close(fd);
        return info;
    } catch (...) {
        ::close(fd);
        throw;
    }
}
} // namespace
Case pending_case(std::string_view name) {
    const auto original = name;
    constexpr std::string_view suffix = ".wal.pending";
    if (!name.ends_with(suffix))
        bad();
    name.remove_suffix(suffix.size());
    std::array<std::uint32_t, 4> v{};
    for (std::size_t i = 0; i < 4; ++i) {
        auto pos = name.find('-');
        auto part = i == 3 ? name : name.substr(0, pos);
        if (part.empty() || (i != 3 && pos == std::string_view::npos))
            bad();
        const auto result = std::from_chars(part.data(), part.data() + part.size(), v[i]);
        if (result.ec != std::errc{} || result.ptr != part.data() + part.size())
            bad();
        if (i != 3)
            name.remove_prefix(pos + 1);
    }
    if (v[0] > 2)
        bad();
    Case c{static_cast<native_design::Cohort>(v[0]), v[1], v[2], v[3]};
    if (!native_campaign::valid(c) || c.cohort == native_design::Cohort::train ||
        directory_name(c, true) != original)
        bad();
    return c;
}
Pending inspect_pending(const std::filesystem::path& p) {
    Pending out{};
    out.id = pending_case(p.filename().string());
    out.path = p;
    struct stat ds{};
    if (::lstat(p.c_str(), &ds) != 0 || !S_ISDIR(ds.st_mode) || ds.st_uid != ::getuid() ||
        (ds.st_mode & 0777) != 0700)
        bad();
    for (const auto& entry : std::filesystem::directory_iterator(p)) {
        const auto name = entry.path().filename().string();
        if (name != "receipt.bin" && name != ".DS_Store" &&
            std::find(filenames.begin(), filenames.end(), name) == filenames.end())
            bad();
        if (out.count >= out.files.size())
            bad();
        auto file = inspect_file(entry.path(), name == "receipt.bin" ? &out.receipt : nullptr);
        if (file.bytes > export_max_bytes - out.bytes)
            bad();
        out.bytes += file.bytes;
        out.files[out.count++] = std::move(file);
    }
    std::sort(out.files.begin(), out.files.begin() + static_cast<std::ptrdiff_t>(out.count),
              [](const FileInfo& a, const FileInfo& b) { return a.name < b.name; });
    if (out.receipt.size() == receipt_bytes) {
        const auto receipt = decode_receipt(out.receipt);
        if (receipt.id != out.id)
            bad();
        for (std::size_t i = 0; i < 3; ++i) {
            const auto it = std::find_if(out.files.begin(),
                                         out.files.begin() + static_cast<std::ptrdiff_t>(out.count),
                                         [&](const FileInfo& f) { return f.name == filenames[i]; });
            if (it != out.files.begin() + static_cast<std::ptrdiff_t>(out.count))
                verify_stream(p / std::string(filenames[i]), receipt.streams[i]);
        }
    }
    return out;
}
void Storage::discard(const Pending& expected, TraceRecovery& report, Diagnostics diag) {
    const auto actual = inspect_pending(expected.path);
    if (actual.id != expected.id || actual.count != expected.count ||
        actual.bytes != expected.bytes || actual.receipt != expected.receipt)
        bad();
    for (std::size_t i = 0; i < actual.count; ++i)
        if (actual.files[i].name != expected.files[i].name ||
            actual.files[i].bytes != expected.files[i].bytes ||
            actual.files[i].hash != expected.files[i].hash)
            bad();
    for (std::size_t i = 0; i < actual.count; ++i) {
        if (::unlink((actual.path / actual.files[i].name).c_str()) != 0)
            bad();
        directory(actual.path);
        ++report.files;
        report.bytes += actual.files[i].bytes;
        diag.notify(TracePhase::recovery_unlinked, static_cast<std::uint32_t>(i + 1));
    }
    if (::rmdir(actual.path.c_str()) != 0)
        bad();
    directory(actual.path.parent_path());
    ++report.directories;
    diag.notify(TracePhase::recovery_removed);
}
} // namespace research::native_trace::recovery_detail
