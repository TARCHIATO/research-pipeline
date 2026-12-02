#include "research/native_archive_result.hpp"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
namespace research::native_execution {
namespace {
[[noreturn]] void bad() {
    throw JournalError(JournalFailure::corrupt, "archive066 bounds/codec/hash/IO");
}
void add(provenance::Sha256& h, const void* p, std::size_t n) {
    if (h.update({static_cast<const std::uint8_t*>(p), n}) != Status::ok)
        bad();
}
struct File {
    int fd{-1};
    std::uint64_t bytes{};
    File(const std::filesystem::path& p, bool create = false) {
        fd = ::open(p.c_str(),
                    (create ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY) | O_CLOEXEC | O_NOFOLLOW,
                    0600);
        if (fd < 0)
            bad();
        struct stat s{};
        if (::fstat(fd, &s) != 0 || !S_ISREG(s.st_mode) || s.st_size < 0 || s.st_nlink != 1 ||
            s.st_uid != ::getuid() || (s.st_mode & 077) != 0 ||
            ::flock(fd, (create ? LOCK_EX : LOCK_SH) | LOCK_NB) != 0) {
            ::close(fd);
            fd = -1;
            bad();
        }
        bytes = static_cast<std::uint64_t>(s.st_size);
    }
    ~File() {
        if (fd >= 0)
            ::close(fd);
    }
    void read(void* p, std::size_t n, std::uint64_t at) {
        if (at > bytes || n > bytes - at)
            bad();
        std::size_t done{};
        while (done < n) {
            auto got =
                ::pread(fd, static_cast<char*>(p) + done, n - done, static_cast<off_t>(at + done));
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            done += static_cast<std::size_t>(got);
        }
    }
    void write(const void* p, std::size_t n) {
        if (n > archive_max_bytes - bytes)
            bad();
        std::size_t done{};
        while (done < n) {
            auto got = ::write(fd, static_cast<const char*>(p) + done, n - done);
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            done += static_cast<std::size_t>(got);
        }
        bytes += n;
    }
};
void sync(int fd) {
    while (::fsync(fd) != 0) {
        if (errno != EINTR)
            bad();
    }
}
void parent_sync(const std::filesystem::path& p) {
    auto folder = p.parent_path().empty() ? std::filesystem::path(".") : p.parent_path();
    int fd = ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        bad();
    try {
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}
std::string header(WalInfo w) {
    std::string b = "RPAZ066\n";
    detail::put(b, 1, 4);
    detail::put(b, w.bytes, 8);
    detail::hash(b, w.hash);
    return b;
}
struct Deflater {
    z_stream z{};
    Deflater() {
        if (deflateInit(&z, 6) != Z_OK)
            bad();
    }
    ~Deflater() {
        deflateEnd(&z);
    }
};
} // namespace
const char* archive_compiled_version() noexcept {
    return ZLIB_VERSION;
}
const char* archive_runtime_version() noexcept {
    return zlibVersion();
}
ArchiveInfo compress_wal(const std::filesystem::path& raw, const std::filesystem::path& target,
                         WalInfo w, ArchivePoll poll, void* context) {
    File input(raw);
    if (!w.bytes || w.bytes > wal_max_bytes || input.bytes != w.bytes)
        bad();
    if (poll)
        poll(context, 52);
    File output(target, true);
    const auto prefix = header(w);
    output.write(prefix.data(), prefix.size());
    provenance::Sha256 body, raw_hash;
    add(body, prefix.data(), prefix.size());
    Deflater state;
    std::array<unsigned char, 16384> in{}, out{};
    std::uint64_t fed{};
    for (;;) {
        if (state.z.avail_in == 0 && fed < w.bytes) {
            auto n = static_cast<std::size_t>(std::min<std::uint64_t>(in.size(), w.bytes - fed));
            input.read(in.data(), n, fed);
            add(raw_hash, in.data(), n);
            fed += n;
            state.z.next_in = in.data();
            state.z.avail_in = static_cast<uInt>(n);
        }
        state.z.next_out = out.data();
        state.z.avail_out = static_cast<uInt>(out.size());
        const auto code = deflate(&state.z, fed == w.bytes ? Z_FINISH : Z_NO_FLUSH);
        if (code != Z_OK && code != Z_STREAM_END)
            bad();
        auto n = out.size() - state.z.avail_out;
        if (n) {
            if (output.bytes + 32 > archive_max_bytes || n > archive_max_bytes - output.bytes - 32)
                bad();
            if (poll)
                poll(context, n);
            output.write(out.data(), n);
            add(body, out.data(), n);
        }
        if (code == Z_STREAM_END)
            break;
    }
    if (state.z.total_in != w.bytes || fed != w.bytes || raw_hash.finish() != w.hash)
        bad();
    const auto footer = body.finish();
    if (poll)
        poll(context, 32);
    output.write(footer.data(), footer.size());
    add(body, footer.data(), footer.size());
    sync(output.fd);
    parent_sync(target);
    return {body.finish(), output.bytes};
}
struct ArchiveReader::Impl {
    File file;
    WalInfo wal;
    ArchiveInfo archive;
    ArchivePoll poll{};
    void* context{};
    z_stream z{};
    bool initialized{}, ended{}, verified{};
    std::array<unsigned char, 16384> in{}, out{};
    std::array<std::byte, 65536> ring{};
    std::uint64_t fed{}, produced{}, payload{};
    provenance::Sha256 body, raw_hash;
    Digest footer{};
    Impl(const std::filesystem::path& p, WalInfo w, ArchiveInfo a, ArchivePoll cb, void* ctx)
        : file(p), wal(w), archive(a), poll(cb), context(ctx) {
        if (!w.bytes || w.bytes > wal_max_bytes || a.bytes < 92 || a.bytes > archive_max_bytes ||
            file.bytes != a.bytes)
            bad();
        std::array<char, 52> h{};
        file.read(h.data(), h.size(), 0);
        auto expected = header(w);
        if (std::string_view(h.data(), h.size()) != expected)
            bad();
        file.read(footer.data(), 32, file.bytes - 32);
        payload = file.bytes - 84;
        add(body, h.data(), h.size());
        if (inflateInit(&z) != Z_OK)
            bad();
        initialized = true;
    }
    ~Impl() {
        if (initialized)
            inflateEnd(&z);
    }
    void pump(std::size_t wanted) {
        if (ended)
            bad();
        if (poll)
            poll(context, 0);
        if (z.avail_in == 0 && fed < payload) {
            auto n = static_cast<std::size_t>(std::min<std::uint64_t>(in.size(), payload - fed));
            file.read(in.data(), n, 52 + fed);
            fed += n;
            add(body, in.data(), n);
            z.next_in = in.data();
            z.avail_in = static_cast<uInt>(n);
        }
        auto capacity = static_cast<uInt>(std::min(wanted, out.size()));
        if (!capacity)
            bad();
        z.next_out = out.data();
        z.avail_out = capacity;
        auto old_in = z.total_in;
        const auto code = inflate(&z, Z_NO_FLUSH);
        if (code != Z_OK && code != Z_STREAM_END)
            bad();
        const auto n = static_cast<std::size_t>(capacity - z.avail_out);
        if (n > wal.bytes - produced)
            bad();
        add(raw_hash, out.data(), n);
        for (std::size_t i = 0; i < n; ++i)
            ring[(produced + i) % ring.size()] = static_cast<std::byte>(out[i]);
        produced += n;
        if (code == Z_STREAM_END)
            ended = true;
        if (!n && old_in == z.total_in && !ended)
            bad();
    }
    void finish() {
        if (verified)
            return;
        if (produced != wal.bytes)
            bad();
        while (!ended)
            pump(1);
        if (produced != wal.bytes || fed != payload || z.avail_in || z.total_in != payload ||
            raw_hash.finish() != wal.hash || body.finish() != footer)
            bad();
        add(body, footer.data(), footer.size());
        if (body.finish() != archive.hash)
            bad();
        verified = true;
    }
};
ArchiveReader::ArchiveReader(const std::filesystem::path& p, WalInfo w, ArchiveInfo a,
                             ArchivePoll poll, void* context)
    : impl_(std::make_unique<Impl>(p, w, a, poll, context)) {}
ArchiveReader::~ArchiveReader() = default;
std::uint64_t ArchiveReader::size() const noexcept {
    return impl_->wal.bytes;
}
void ArchiveReader::read(std::span<std::byte> b, std::uint64_t at) {
    auto& s = *impl_;
    if (b.size() > s.ring.size() || at > s.wal.bytes || b.size() > s.wal.bytes - at ||
        (s.produced > s.ring.size() && at < s.produced - s.ring.size()))
        bad();
    const auto end = at + b.size();
    while (s.produced < end)
        s.pump(static_cast<std::size_t>(end - s.produced));
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = s.ring[(at + i) % s.ring.size()];
}
void ArchiveReader::finish() {
    impl_->finish();
}
void inspect_archive(const std::filesystem::path& path, const ArchiveResult& w, ArchivePoll poll,
                     void* context) {
    ArchiveReader reader(path, w.durable.wal, w.archive, poll, context);
    inspect_wal_input(reader, w.durable);
}
} // namespace research::native_execution
