#include "research/journal.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <span>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research {
namespace {
constexpr std::array<std::byte, 8> magic{std::byte{'R'}, std::byte{'P'}, std::byte{'J'},
                                         std::byte{'N'}, std::byte{'L'}, std::byte{'0'},
                                         std::byte{'0'}, std::byte{'9'}};
constexpr std::size_t max_header = 1024, min_header = 156, min_event = 22, max_event = 256;
void put(std::span<std::byte> b, std::size_t at, std::uint64_t value, std::size_t n = 8) noexcept {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>((value >> (8 * i)) & 255U);
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) noexcept {
    std::uint64_t value{};
    for (std::size_t i = 0; i < n; ++i)
        value |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return value;
}
[[noreturn]] void io_error(const char* what) {
    throw JournalError(JournalFailure::io, std::string(what) + ": " + std::strerror(errno));
}
void sync_file(int fd) {
    while (::fsync(fd) != 0) {
        if (errno != EINTR)
            io_error("fsync");
    }
}
void read_at(int fd, std::span<std::byte> b, std::uint64_t offset) {
    std::size_t done{};
    while (done < b.size()) {
        const auto got =
            ::pread(fd, b.data() + done, b.size() - done, static_cast<off_t>(offset + done));
        if (got < 0) {
            if (errno == EINTR)
                continue;
            io_error("pread");
        }
        if (got == 0)
            throw JournalError(JournalFailure::truncated, "Unexpected EOF");
        done += static_cast<std::size_t>(got);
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
            io_error("pwrite");
        }
        if (n == 0)
            throw JournalError(JournalFailure::io, "Zero-byte journal write");
        done += static_cast<std::size_t>(n);
    }
}
std::uint64_t file_size(int fd) {
    struct stat s{};
    if (::fstat(fd, &s) != 0)
        io_error("fstat");
    if (!S_ISREG(s.st_mode) || s.st_size < 0)
        throw JournalError(JournalFailure::io, "Journal must be a regular file");
    return static_cast<std::uint64_t>(s.st_size);
}
} // namespace
DurableSession::DurableSession(const std::filesystem::path& path, const PipelineConfig* c,
                               TailPolicy policy) {
    try {
        const int flags = O_RDWR | O_CLOEXEC | (c ? O_CREAT | O_EXCL : 0);
        fd_ = ::open(path.c_str(), flags, 0600);
        if (fd_ < 0)
            io_error("open journal");
        if (::flock(fd_, LOCK_EX | LOCK_NB) != 0)
            throw JournalError(JournalFailure::locked, "Journal already has a writer");
        if (c) {
            create_header(*c);
            auto parent = path.parent_path();
            if (parent.empty())
                parent = ".";
            const int parent_fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (parent_fd < 0)
                io_error("open journal parent");
            try {
                sync_file(parent_fd);
            } catch (...) {
                ::close(parent_fd);
                throw;
            }
            ::close(parent_fd);
        } else
            recover(policy);
    } catch (...) {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = -1;
        throw;
    }
}
DurableSession::~DurableSession() {
    if (fd_ >= 0)
        ::close(fd_);
}
std::unique_ptr<DurableSession> DurableSession::create(const std::filesystem::path& p,
                                                       const PipelineConfig& c) {
    return std::unique_ptr<DurableSession>(new DurableSession(p, &c, TailPolicy::reject));
}
std::unique_ptr<DurableSession> DurableSession::open(const std::filesystem::path& p,
                                                     TailPolicy policy) {
    return std::unique_ptr<DurableSession>(new DurableSession(p, nullptr, policy));
}
void DurableSession::create_header(const PipelineConfig& c) {
    engine_ = std::make_unique<SessionEngine>(c);
    if (!engine_->valid_config())
        throw JournalError(JournalFailure::incompatible, "Invalid session configuration");
    const auto cfg = encode_config(c);
    if (!cfg)
        throw JournalError(JournalFailure::incompatible, "Configuration encoding failed");
    static_assert(sizeof(source_hash) == 65);
    const std::size_t n = 148 + cfg.value.size + 8;
    std::array<std::byte, max_header> storage{};
    std::span<std::byte> header{storage.data(), n};
    std::copy(magic.begin(), magic.end(), header.begin());
    put(header, 8, n, 4);
    put(header, 12, account_journal_schema, 4);
    for (std::size_t i = 0; i < 64; ++i)
        header[16 + i] = static_cast<std::byte>(source_hash[i]);
    for (std::size_t i = 0; i < 64; ++i)
        header[80 + i] = static_cast<std::byte>(build_contract_hash[i]);
    put(header, 144, cfg.value.size, 4);
    std::copy(cfg.value.view().begin(), cfg.value.view().end(), header.begin() + 148);
    chain_ = crc64(header.first(n - 8));
    put(header, n - 8, chain_);
    write_at(fd_, header, 0);
    sync_file(fd_);
    offset_ = n;
    recovery_.verified_bytes = n;
}
void DurableSession::recover(TailPolicy policy) {
    const auto size = file_size(fd_);
    if (size < 12)
        throw JournalError(JournalFailure::truncated, "Incomplete journal header");
    std::array<std::byte, max_header> header_storage{};
    read_at(fd_, std::span{header_storage}.first(12), 0);
    if (!std::equal(magic.begin(), magic.end(), header_storage.begin()))
        throw JournalError(JournalFailure::incompatible, "Journal magic mismatch");
    const auto n = get(header_storage, 8, 4);
    if (n < min_header || n > max_header)
        throw JournalError(JournalFailure::corrupt, "Invalid journal header length");
    if (size < n)
        throw JournalError(JournalFailure::truncated, "Incomplete journal header");
    std::span<std::byte> header{header_storage.data(), static_cast<std::size_t>(n)};
    read_at(fd_, header, 0);
    if (get(header, 12, 4) != account_journal_schema)
        throw JournalError(JournalFailure::incompatible, "Journal schema mismatch");
    chain_ = get(header, header.size() - 8);
    if (chain_ != crc64(header.first(header.size() - 8)))
        throw JournalError(JournalFailure::corrupt, "Header checksum mismatch");
    for (std::size_t i = 0; i < 64; ++i)
        if (header[16 + i] != static_cast<std::byte>(source_hash[i]))
            throw JournalError(JournalFailure::incompatible,
                               "Journal belongs to a different source build");
    for (std::size_t i = 0; i < 64; ++i)
        if (header[80 + i] != static_cast<std::byte>(build_contract_hash[i]))
            throw JournalError(JournalFailure::incompatible,
                               "Journal belongs to a different compilation contract");
    const auto config_size = get(header, 144, 4);
    if (config_size + 156 != n)
        throw JournalError(JournalFailure::corrupt, "Configuration length mismatch");
    const auto config = decode_config(header.subspan(148, static_cast<std::size_t>(config_size)));
    if (!config)
        throw JournalError(JournalFailure::corrupt, "Invalid configuration encoding");
    engine_ = std::make_unique<SessionEngine>(config.value);
    if (!engine_->valid_config())
        throw JournalError(JournalFailure::incompatible, "Invalid persisted configuration");
    offset_ = n;
    while (offset_ < size) {
        const auto remaining = size - offset_;
        if (remaining < 8)
            break;
        std::array<std::byte, max_event + 24> storage{};
        read_at(fd_, std::span{storage}.first(8), offset_);
        const auto payload = get(storage, 0, 4);
        if ((payload ^ get(storage, 4, 4)) != UINT64_C(0xffffffff))
            throw JournalError(JournalFailure::corrupt, "Event length complement mismatch");
        if (payload < min_event || payload > max_event)
            throw JournalError(JournalFailure::corrupt, "Invalid event frame length");
        const auto total = payload + 24;
        if (remaining < total)
            break;
        const std::span<std::byte> frame{storage.data(), static_cast<std::size_t>(total)};
        read_at(fd_, frame, offset_);
        if (get(frame, 8) != chain_)
            throw JournalError(JournalFailure::corrupt, "Journal chain mismatch");
        const auto checksum = get(frame, frame.size() - 8);
        if (checksum != crc64(frame.first(frame.size() - 8)))
            throw JournalError(JournalFailure::corrupt, "Event checksum mismatch");
        const auto event = decode_event(frame.subspan(16, static_cast<std::size_t>(payload)));
        if (!event || engine_->envelope_status(event.value) != Status::ok)
            throw JournalError(JournalFailure::corrupt, "Invalid event sequence or envelope");
        const auto result = engine_->apply(event.value);
        if (!result.consumed)
            throw JournalError(JournalFailure::corrupt, "Journal event was not replayed");
        chain_ = checksum;
        offset_ += total;
        ++recovery_.events;
    }
    recovery_.verified_bytes = offset_;
    if (offset_ != size) {
        if (policy == TailPolicy::reject)
            throw JournalError(JournalFailure::truncated,
                               "Incomplete event tail; explicit recovery policy required");
        if (::ftruncate(fd_, static_cast<off_t>(offset_)) != 0)
            io_error("truncate incomplete tail");
        sync_file(fd_);
        recovery_.truncated_bytes = size - offset_;
    }
}
DurableOutcome DurableSession::append(const Event& e) {
    if (poisoned_)
        throw JournalError(JournalFailure::poisoned,
                           "Previous IO failure: close and recover the journal");
    const auto envelope = engine_->envelope_status(e);
    if (envelope == Status::duplicate)
        return {engine_->apply(e), true};
    if (envelope != Status::ok)
        return {engine_->apply(e), false};
    const auto payload = encode_event(e);
    const std::size_t total = payload.value.size + 24;
    std::array<std::byte, max_event + 24> storage{};
    std::span<std::byte> frame{storage.data(), total};
    put(frame, 0, payload.value.size, 4);
    put(frame, 4, static_cast<std::uint64_t>(payload.value.size) ^ UINT64_C(0xffffffff), 4);
    put(frame, 8, chain_);
    std::copy(payload.value.view().begin(), payload.value.view().end(), frame.begin() + 16);
    const auto checksum = crc64(frame.first(total - 8));
    put(frame, total - 8, checksum);
    if (offset_ > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()) - total)
        throw JournalError(JournalFailure::io, "Journal offset overflow");
    try {
        write_at(fd_, frame, offset_);
        sync_file(fd_);
    } catch (...) {
        poisoned_ = true;
        throw;
    }
    const auto result = engine_->apply(e);
    if (!result.consumed) {
        poisoned_ = true;
        throw JournalError(JournalFailure::poisoned,
                           "Durable event not applied; recover before continuing");
    }
    chain_ = checksum;
    offset_ += total;
    return {result, true};
}
Result<Event> DurableSession::read_event(std::uint64_t& cursor) const {
    if (cursor == 0) {
        std::array<std::byte, 12> h{};
        read_at(fd_, h, 0);
        cursor = get(h, 8, 4);
    }
    if (cursor == offset_)
        return {{}, Status::unavailable};
    if (cursor > offset_ || offset_ - cursor < 24)
        throw JournalError(JournalFailure::corrupt, "Invalid account cursor");
    std::array<std::byte, max_event + 24> bytes{};
    read_at(fd_, std::span{bytes}.first(16), cursor);
    const auto n = get(bytes, 0, 4);
    if (n > max_event || n + 24 > offset_ - cursor)
        throw JournalError(JournalFailure::corrupt, "Invalid account frame");
    auto b = std::span{bytes}.first(static_cast<std::size_t>(n + 24));
    read_at(fd_, b, cursor);
    if (get(b, b.size() - 8) != crc64(b.first(b.size() - 8)))
        throw JournalError(JournalFailure::corrupt, "Account cursor CRC");
    auto e = decode_event(b.subspan(16, static_cast<std::size_t>(n)));
    if (!e)
        throw JournalError(JournalFailure::corrupt, "Account cursor codec");
    cursor += n + 24;
    return e;
}
} // namespace research
