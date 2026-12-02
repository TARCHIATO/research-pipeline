#include "research/native_trace_result.hpp"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <set>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
namespace research::native_trace {
namespace {
[[noreturn]] void bad() {
    throw JournalError(JournalFailure::corrupt, "trace067 IO/codec/bound/hash");
}
void add(provenance::Sha256& h, const void* b, std::size_t n) {
    if (h.update({static_cast<const std::uint8_t*>(b), n}) != Status::ok)
        bad();
}
struct File {
    int fd{-1};
    std::uint64_t size{};
    File(const std::filesystem::path& p, bool create) {
        fd = ::open(p.c_str(),
                    (create ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY) | O_NOFOLLOW | O_CLOEXEC,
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
        size = static_cast<std::uint64_t>(s.st_size);
    }
    ~File() {
        if (fd >= 0)
            ::close(fd);
    }
    void write(const unsigned char* b, std::size_t n) {
        std::size_t done{};
        while (done < n) {
            auto got = ::write(fd, b + done, n - done);
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            done += static_cast<std::size_t>(got);
        }
        size += n;
    }
    void read(unsigned char* b, std::size_t n, std::uint64_t at) {
        if (at > size || n > size - at)
            bad();
        std::size_t done{};
        while (done < n) {
            auto got = ::pread(fd, b + done, n - done, static_cast<off_t>(at + done));
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            done += static_cast<std::size_t>(got);
        }
    }
};
} // namespace
struct GzipBuffer::Impl {
    File file;
    WriteBudget& budget;
    Poll poll{};
    void* context{};
    z_stream z{};
    bool initialized{}, failed{}, finished{};
    StreamInfo info{};
    std::array<unsigned char, 8192> input{};
    std::size_t used{};
    std::array<unsigned char, 16384> output{};
    provenance::Sha256 raw_hash, compressed_hash;
    Impl(const std::filesystem::path& p, WriteBudget& b, Poll cb, void* ctx)
        : file(p, true), budget(b), poll(cb), context(ctx) {
        if (deflateInit2(&z, 6, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            bad();
        initialized = true;
    }
    ~Impl() {
        if (initialized)
            deflateEnd(&z);
    }
    void flush(bool final) {
        z.next_in = input.data();
        z.avail_in = static_cast<uInt>(used);
        for (;;) {
            z.next_out = output.data();
            z.avail_out = static_cast<uInt>(output.size());
            auto code = deflate(&z, final ? Z_FINISH : Z_NO_FLUSH);
            if (code != Z_OK && code != Z_STREAM_END)
                bad();
            auto n = output.size() - z.avail_out;
            if (n) {
                if (budget.compressed > budget.compressed_limit ||
                    n > budget.compressed_limit - budget.compressed)
                    bad();
                if (poll)
                    poll(context, n);
                file.write(output.data(), n);
                add(compressed_hash, output.data(), n);
                budget.compressed += n;
                info.compressed += n;
            }
            if (code == Z_STREAM_END) {
                finished = true;
                break;
            }
            if (!final && z.avail_in == 0)
                break;
        }
        used = 0;
    }
    void append(const char* b, std::size_t n) {
        if (failed || finished || budget.raw > budget.raw_limit ||
            n > budget.raw_limit - budget.raw)
            bad();
        budget.raw += n;
        info.raw += n;
        add(raw_hash, b, n);
        while (n) {
            auto count = std::min(n, input.size() - used);
            std::copy_n(reinterpret_cast<const unsigned char*>(b), count, input.data() + used);
            used += count;
            b += count;
            n -= count;
            if (used == input.size())
                flush(false);
        }
    }
};
GzipBuffer::GzipBuffer(const std::filesystem::path& p, WriteBudget& b, Poll cb, void* ctx)
    : impl_(std::make_unique<Impl>(p, b, cb, ctx)) {}
GzipBuffer::~GzipBuffer() = default;
GzipBuffer::int_type GzipBuffer::overflow(int_type ch) {
    if (traits_type::eq_int_type(ch, traits_type::eof()))
        return traits_type::not_eof(ch);
    try {
        const char c = traits_type::to_char_type(ch);
        impl_->append(&c, 1);
        return ch;
    } catch (...) {
        impl_->failed = true;
        return traits_type::eof();
    }
}
std::streamsize GzipBuffer::xsputn(const char* b, std::streamsize n) {
    if (n < 0)
        return 0;
    try {
        impl_->append(b, static_cast<std::size_t>(n));
        return n;
    } catch (...) {
        impl_->failed = true;
        return 0;
    }
}
int GzipBuffer::sync() {
    return impl_->failed ? -1 : 0;
}
StreamInfo GzipBuffer::finish() {
    auto& s = *impl_;
    if (s.failed || s.finished)
        bad();
    try {
        s.flush(true);
        while (::fsync(s.file.fd) != 0) {
            if (errno != EINTR)
                bad();
        }
        s.info.raw_sha = s.raw_hash.finish();
        s.info.compressed_sha = s.compressed_hash.finish();
        return s.info;
    } catch (...) {
        s.failed = true;
        throw;
    }
}
bool GzipBuffer::failed() const noexcept {
    return impl_->failed;
}
void verify_stream(const std::filesystem::path& p, const StreamInfo& s) {
    File f(p, false);
    if (f.size != s.compressed || f.size < 20 || f.size > export_max_bytes || s.raw > raw_max_bytes)
        bad();
    z_stream z{};
    if (inflateInit2(&z, 31) != Z_OK)
        bad();
    try {
        std::array<unsigned char, 16384> in{}, out{};
        std::uint64_t fed{}, raw{};
        provenance::Sha256 compressed, plain;
        bool ended{};
        while (!ended) {
            if (!z.avail_in && fed < f.size) {
                auto n = static_cast<std::size_t>(std::min<std::uint64_t>(in.size(), f.size - fed));
                f.read(in.data(), n, fed);
                fed += n;
                add(compressed, in.data(), n);
                z.next_in = in.data();
                z.avail_in = static_cast<uInt>(n);
            }
            z.next_out = out.data();
            z.avail_out = static_cast<uInt>(out.size());
            auto old = z.total_in;
            auto code = inflate(&z, Z_NO_FLUSH);
            if (code != Z_OK && code != Z_STREAM_END)
                bad();
            auto n = out.size() - z.avail_out;
            if (raw > s.raw || n > s.raw - raw)
                bad();
            raw += n;
            add(plain, out.data(), n);
            ended = code == Z_STREAM_END;
            if (!n && old == z.total_in && !ended)
                bad();
        }
        if (fed != f.size || z.avail_in || z.total_in != f.size || raw != s.raw ||
            plain.finish() != s.raw_sha || compressed.finish() != s.compressed_sha)
            bad();
    } catch (...) {
        inflateEnd(&z);
        throw;
    }
    inflateEnd(&z);
}
void inspect_export(const std::filesystem::path& dir, const Receipt& r) {
    struct stat ds{};
    if (::lstat(dir.c_str(), &ds) != 0 || !S_ISDIR(ds.st_mode) || ds.st_uid != ::getuid() ||
        (ds.st_mode & 077) != 0)
        bad();
    std::set<std::string> found;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.path().filename() == ".DS_Store")
            continue;
        if (e.is_symlink() || !e.is_regular_file())
            bad();
        found.insert(e.path().filename().string());
    }
    const std::set<std::string> expected{"timeline.csv.gz", "points.csv.gz", "coverage.bin.gz",
                                         "receipt.bin"};
    if (found != expected)
        bad();
    File receipt(dir / "receipt.bin", false);
    if (receipt.size != receipt_bytes)
        bad();
    std::string bytes(receipt_bytes, '\0');
    receipt.read(reinterpret_cast<unsigned char*>(bytes.data()), bytes.size(), 0);
    if (bytes != encode_receipt(r))
        bad();
    for (std::size_t i = 0; i < 3; ++i)
        verify_stream(dir / std::string(filenames[i]), r.streams[i]);
}
} // namespace research::native_trace
