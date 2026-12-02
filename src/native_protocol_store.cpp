#include "research/build.hpp"
#include "research/native_protocol.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research::native_protocol {
namespace {
[[noreturn]] void fail(const char* message) {
    throw JournalError(JournalFailure::io, std::string(message) + ": " + std::strerror(errno));
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            fail("protocol fsync");
}
void put(std::span<std::byte> b, std::size_t at, std::uint64_t value, std::size_t n = 8) {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>(value >> (8 * i));
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) {
    std::uint64_t value{};
    for (std::size_t i = 0; i < n; ++i)
        value |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return value;
}
void read_at(int fd, std::span<std::byte> b, std::uint64_t offset) {
    std::size_t done{};
    while (done < b.size()) {
        const auto n =
            ::pread(fd, b.data() + done, b.size() - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            fail("protocol read");
        }
        if (n == 0)
            throw JournalError(JournalFailure::truncated, "protocol EOF");
        done += static_cast<std::size_t>(n);
    }
}
void write_at(int fd, std::span<const std::byte> b, std::uint64_t offset) {
    std::size_t done{};
    while (done < b.size()) {
        const auto n =
            ::pwrite(fd, b.data() + done, b.size() - done, static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            fail("protocol write");
        }
        if (n == 0)
            throw JournalError(JournalFailure::io, "zero protocol write");
        done += static_cast<std::size_t>(n);
    }
}
std::string read(const std::filesystem::path& p, std::size_t maximum = 65536) {
    if (std::filesystem::is_symlink(p) || !std::filesystem::is_regular_file(p))
        throw JournalError(JournalFailure::corrupt, "regular protocol file required");
    const auto size = std::filesystem::file_size(p);
    if (size > maximum)
        throw JournalError(JournalFailure::corrupt, "protocol file capacity");
    std::string text(static_cast<std::size_t>(size), '\0');
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::failbit | std::ios::badbit);
    if (size)
        f.read(text.data(), static_cast<std::streamsize>(size));
    return text;
}
void write_new(const std::filesystem::path& p, std::string_view text) {
    const auto fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        fail("protocol exclusive create");
    try {
        write_at(fd, {reinterpret_cast<const std::byte*>(text.data()), text.size()}, 0);
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    if (::close(fd) != 0)
        fail("protocol close");
}
void sync_directory(const std::filesystem::path& p) {
    const auto fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        fail("protocol directory");
    try {
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}
Digest parse_hash(std::string_view s) {
    Digest out{};
    if (s.size() != 64)
        throw JournalError(JournalFailure::corrupt, "hash length");
    for (std::size_t n = 0; n < 32; ++n) {
        auto digit = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        };
        const auto a = digit(s[2 * n]), b = digit(s[2 * n + 1]);
        if (a < 0 || b < 0)
            throw JournalError(JournalFailure::corrupt, "hash syntax");
        out[n] = static_cast<std::uint8_t>(a * 16 + b);
    }
    return out;
}
std::string root_text(const Digest& r) {
    return {reinterpret_cast<const char*>(r.data()), r.size()};
}
Digest read_root(const std::filesystem::path& dir, const Frozen& f) {
    const auto bytes = read(dir / "seed.root", 32);
    if (bytes.size() != 32 || provenance::sha256(bytes) != f.design.seed_commit)
        throw JournalError(JournalFailure::corrupt, "root commitment");
    Digest out{};
    std::copy(bytes.begin(), bytes.end(), reinterpret_cast<char*>(out.data()));
    return out;
}
} // namespace
Digest file_sha256(const std::filesystem::path& path) {
    if (std::filesystem::is_symlink(path) || !std::filesystem::is_regular_file(path))
        throw JournalError(JournalFailure::corrupt, "regular artifact required");
    provenance::Sha256 hash;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("artifact open");
    std::array<std::uint8_t, 8192> buffer{};
    while (in) {
        in.read(reinterpret_cast<char*>(buffer.data()),
                static_cast<std::streamsize>(buffer.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        if (hash.update({buffer.data(), n}) != Status::ok)
            throw JournalError(JournalFailure::corrupt, "artifact hash capacity");
    }
    if (!in.eof())
        fail("artifact read");
    return hash.finish();
}
Frozen freeze(const std::filesystem::path& dir, Role role, std::string_view inventory) {
    if (role > Role::reserved_synthetic ||
        provenance::hex(provenance::sha256(inventory)) != source_hash)
        throw JournalError(JournalFailure::incompatible, "creator source inventory");
    if (!std::filesystem::create_directory(dir))
        throw JournalError(JournalFailure::io, "new protocol directory required");
    Digest root{};
    if (role == Role::public_fixture)
        root = provenance::sha256("NATIVE049_PUBLIC_FIXTURE_NOT_RESERVED");
    else if (::getentropy(root.data(), root.size()) != 0)
        fail("seed entropy");
    Design d{};
    d.role = role;
    d.seed_commit = provenance::sha256(root_text(root));
    d.campaign = provenance::sha256("RPNATIVEID001\n" + root_text(root));
    d.creator_source = parse_hash(source_hash);
    const auto text = encode(d);
    const auto digest = commitment(d);
    const auto c = encode_source_config(profile());
    if (!c)
        throw JournalError(JournalFailure::incompatible, "base profile codec");
    write_new(dir / "seed.root", root_text(root));
    write_new(dir / "design.txt", text);
    write_new(dir / "specification.txt", specification());
    write_new(dir / "base-source-config.bin",
              {reinterpret_cast<const char*>(c.value.bytes.data()), c.value.size});
    write_new(dir / "source-manifest.sha256", inventory);
    write_new(dir / "frozen.ok", provenance::hex(digest) + "\n");
    sync_directory(dir);
    auto parent = dir.parent_path();
    if (parent.empty())
        parent = ".";
    sync_directory(parent);
    return {d, digest};
}
Frozen load(const std::filesystem::path& dir, Digest external) {
    if (std::filesystem::is_symlink(dir) || !std::filesystem::is_directory(dir))
        throw JournalError(JournalFailure::corrupt, "protocol directory required");
    const auto text = read(dir / "design.txt");
    const auto d = decode(text);
    if (!d || provenance::sha256(text) != external ||
        read(dir / "frozen.ok", 65) != provenance::hex(external) + "\n" ||
        read(dir / "specification.txt") != specification())
        throw JournalError(JournalFailure::corrupt, "design commitment");
    const auto cfg = encode_source_config(profile());
    if (!cfg)
        throw JournalError(JournalFailure::incompatible, "profile codec");
    if (read(dir / "base-source-config.bin") !=
            std::string(reinterpret_cast<const char*>(cfg.value.bytes.data()), cfg.value.size) ||
        file_sha256(dir / "source-manifest.sha256") != d.value.creator_source)
        throw JournalError(JournalFailure::corrupt, "frozen design artifacts");
    Frozen frozen{d.value, external};
    (void)read_root(dir, frozen);
    return frozen;
}
Ledger::Ledger(const std::filesystem::path& dir, Frozen frozen, const Digest& root, bool create)
    : frozen_(frozen), root_(root) {
    try {
        fd_ = ::open((dir / "progress.journal").c_str(),
                     O_RDWR | O_CLOEXEC | O_NOFOLLOW | (create ? O_CREAT | O_EXCL : 0), 0600);
        if (fd_ < 0)
            fail("ledger open");
        if (::flock(fd_, LOCK_EX | LOCK_NB) != 0)
            throw JournalError(JournalFailure::locked, "protocol ledger locked");
        struct stat stat{};
        if (::fstat(fd_, &stat) != 0)
            fail("ledger stat");
        if (!S_ISREG(stat.st_mode) || stat.st_size < 0)
            throw JournalError(JournalFailure::corrupt, "ledger file");
        std::array<std::byte, 48> header{};
        const std::string_view magic = "RPNPRG01";
        for (std::size_t n = 0; n < 8; ++n)
            header[n] = static_cast<std::byte>(magic[n]);
        for (std::size_t n = 0; n < 32; ++n)
            header[n + 8] = static_cast<std::byte>(frozen.external[n]);
        put(header, 40, crc64(std::span<const std::byte>(header).first(40)));
        if (create) {
            write_at(fd_, header, 0);
            sync(fd_);
            sync_directory(dir);
        } else {
            std::array<std::byte, 48> actual{};
            read_at(fd_, actual, 0);
            if (actual != header)
                throw JournalError(JournalFailure::corrupt, "ledger header");
        }
        chain_ = get(header, 40);
        offset_ = 48;
        const auto size = create ? 48 : static_cast<std::uint64_t>(stat.st_size);
        while (offset_ < size) {
            if (size - offset_ < 16)
                throw JournalError(JournalFailure::truncated, "ledger frame header");
            std::array<std::byte, 16> h{};
            read_at(fd_, h, offset_);
            const auto n = get(h, 0, 4);
            if (n == 0 || n > 320 || ((n ^ get(h, 4, 4)) != UINT32_MAX) || get(h, 8) != chain_)
                throw JournalError(JournalFailure::corrupt, "ledger frame header");
            if (size - offset_ < n + 24)
                throw JournalError(JournalFailure::truncated, "ledger frame tail");
            std::array<std::byte, 344> frame{};
            auto view = std::span<std::byte>(frame).first(static_cast<std::size_t>(n + 24));
            read_at(fd_, view, offset_);
            const auto crc = crc64(std::span<const std::byte>(view).first(view.size() - 8));
            if (get(view, view.size() - 8) != crc)
                throw JournalError(JournalFailure::corrupt, "ledger CRC");
            const auto record = decode_record(
                std::span<const std::byte>(view).subspan(16, static_cast<std::size_t>(n)));
            if (!record || machine_.apply(record.value) != Status::ok)
                throw JournalError(JournalFailure::corrupt, "ledger state transition");
            chain_ = crc;
            offset_ += n + 24;
        }
    } catch (...) {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = -1;
        throw;
    }
}
Ledger::~Ledger() {
    if (fd_ >= 0)
        ::close(fd_);
}
std::unique_ptr<Ledger> Ledger::create(const std::filesystem::path& dir, Digest external) {
    auto f = load(dir, external);
    return std::unique_ptr<Ledger>(new Ledger(dir, f, read_root(dir, f), true));
}
std::unique_ptr<Ledger> Ledger::open(const std::filesystem::path& dir, Digest external) {
    auto f = load(dir, external);
    return std::unique_ptr<Ledger>(new Ledger(dir, f, read_root(dir, f), false));
}
Result<Digest> Ledger::append(const Record& record) {
    if (poisoned_)
        throw JournalError(JournalFailure::poisoned, "protocol ledger poisoned");
    auto next = machine_;
    const auto status = next.apply(record);
    if (status != Status::ok)
        return {{}, status};
    const auto encoded = encode_record(record);
    if (!encoded)
        return {{}, encoded.status};
    Result<Digest> key{{}, Status::ok};
    if (record.kind == Kind::issue) {
        key = case_key(frozen_.design, root_, record.cohort, record.family, record.ordinal);
        if (!key)
            return key;
    }
    std::array<std::byte, 344> frame{};
    const auto n = encoded.value.size;
    auto view = std::span<std::byte>(frame).first(n + 24);
    put(view, 0, n, 4);
    put(view, 4, static_cast<std::uint32_t>(~static_cast<std::uint32_t>(n)), 4);
    put(view, 8, chain_);
    std::copy(encoded.value.view().begin(), encoded.value.view().end(), view.begin() + 16);
    const auto crc = crc64(std::span<const std::byte>(view).first(view.size() - 8));
    put(view, view.size() - 8, crc);
    try {
        write_at(fd_, view, offset_);
        sync(fd_);
    } catch (...) {
        poisoned_ = true;
        throw;
    }
    machine_ = next;
    offset_ += view.size();
    chain_ = crc;
    return key;
}
Result<Digest> Ledger::replay(Cohort c, std::uint32_t f, std::uint32_t n, Digest artifact) const {
    if (poisoned_ || !machine_.can_replay(c, f, n, artifact))
        return {{}, Status::wrong_state};
    return case_key(frozen_.design, root_, c, f, n);
}
} // namespace research::native_protocol
