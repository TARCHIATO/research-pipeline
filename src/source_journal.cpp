#include "research/source_journal.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research {
namespace {
constexpr std::array<std::byte, 8> magic{std::byte{'R'}, std::byte{'P'}, std::byte{'S'},
                                         std::byte{'R'}, std::byte{'C'}, std::byte{'0'},
                                         std::byte{'0'}, std::byte{'7'}};
constexpr std::size_t max_payload = 16384, max_header = 16540;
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

[[noreturn]] void corrupt(const char* s) {
    throw JournalError(JournalFailure::corrupt, s);
}
} // namespace
SourceJournal::SourceJournal(const std::filesystem::path& path, const SourceConfig* cfg,
                             TailPolicy policy) {
    try {
        fd_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC | (cfg ? O_CREAT | O_EXCL : 0), 0600);
        if (fd_ < 0)
            io_error("open source WAL");
        if (::flock(fd_, LOCK_EX | LOCK_NB) != 0)
            throw JournalError(JournalFailure::locked, "Source WAL already locked");
        if (cfg) {
            const auto encoded = encode_source_config(*cfg);
            if (!encoded)
                throw JournalError(JournalFailure::incompatible, "Source config codec");
            config_ = *cfg;
            header_ = 156 + encoded.value.size;
            std::array<std::byte, max_header> storage{};
            auto h = std::span{storage}.first(static_cast<std::size_t>(header_));
            std::copy(magic.begin(), magic.end(), h.begin());
            put(h, 8, header_, 4);
            put(h, 12, source_schema, 4);
            for (std::size_t j = 0; j < 64; ++j) {
                h[16 + j] = static_cast<std::byte>(source_hash[j]);
                h[80 + j] = static_cast<std::byte>(build_contract_hash[j]);
            }
            put(h, 144, encoded.value.size, 4);
            std::copy(encoded.value.view().begin(), encoded.value.view().end(), h.begin() + 148);
            chain_ = crc64(h.first(h.size() - 8));
            put(h, h.size() - 8, chain_);
            write_at(fd_, h, 0);
            sync_file(fd_);
            offset_ = header_;
            auto parent = path.parent_path();
            if (parent.empty())
                parent = ".";
            const auto p = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (p < 0)
                io_error("open source parent");
            try {
                sync_file(p);
            } catch (...) {
                ::close(p);
                throw;
            }
            ::close(p);
        } else {
            const auto size = file_size(fd_);
            if (size < 12)
                throw JournalError(JournalFailure::truncated, "Source header incomplete");
            std::array<std::byte, max_header> bytes{};
            read_at(fd_, std::span{bytes}.first(12), 0);
            if (!std::equal(magic.begin(), magic.end(), bytes.begin()))
                throw JournalError(JournalFailure::incompatible, "Source signature mismatch");
            header_ = get(bytes, 8, 4);
            if (header_ < 156 || header_ > max_header)
                corrupt("Source header length");
            if (size < header_)
                throw JournalError(JournalFailure::truncated, "Source header incomplete");
            auto h = std::span{bytes}.first(static_cast<std::size_t>(header_));
            read_at(fd_, h, 0);
            chain_ = get(h, h.size() - 8);
            if (crc64(h.first(h.size() - 8)) != chain_)
                corrupt("Source header CRC");
            if (get(h, 12, 4) != source_schema)
                throw JournalError(JournalFailure::incompatible, "Source schema");
            for (std::size_t j = 0; j < 64; ++j)
                if (h[16 + j] != static_cast<std::byte>(source_hash[j]) ||
                    h[80 + j] != static_cast<std::byte>(build_contract_hash[j]))
                    throw JournalError(JournalFailure::incompatible, "Source build contract");
            const auto n = get(h, 144, 4);
            if (n + 156 != header_)
                corrupt("Source config length");
            const auto config = decode_source_config(h.subspan(148, static_cast<std::size_t>(n)));
            if (!config)
                corrupt("Source config codec");
            config_ = config.value;
            offset_ = header_;
            while (offset_ < size) {
                const auto left = size - offset_;
                if (left < 8)
                    break;
                std::array<std::byte, max_payload + 24> b{};
                read_at(fd_, std::span{b}.first(8), offset_);
                const auto payload = get(b, 0, 4);
                if ((payload ^ get(b, 4, 4)) != UINT64_C(0xffffffff) || payload < 21 ||
                    payload > max_payload)
                    corrupt("Source frame length");
                if (left < payload + 24)
                    break;
                auto frame = std::span{b}.first(static_cast<std::size_t>(payload + 24));
                read_at(fd_, frame, offset_);
                const auto crc = get(frame, frame.size() - 8);
                if (get(frame, 8) != chain_ || crc64(frame.first(frame.size() - 8)) != crc)
                    corrupt("Source frame CRC/chain");
                const auto input =
                    decode_source_input(frame.subspan(16, static_cast<std::size_t>(payload)));
                if (!input || sequence_ == UINT64_MAX || input.value.sequence != sequence_ + 1 ||
                    input.value.available.value < now_.value)
                    corrupt("Source frame envelope");
                sequence_ = input.value.sequence;
                now_ = input.value.available;
                chain_ = crc;
                offset_ += payload + 24;
                ++recovery_.events;
            }
            if (offset_ != size) {
                if (policy == TailPolicy::reject)
                    throw JournalError(JournalFailure::truncated,
                                       "Incomplete source tail; explicit repair policy required");
                if (::ftruncate(fd_, static_cast<off_t>(offset_)) != 0)
                    io_error("source truncate");
                sync_file(fd_);
                recovery_.truncated_bytes = size - offset_;
            }
        }
        recovery_.verified_bytes = offset_;
    } catch (...) {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = -1;
        throw;
    }
}
SourceJournal::~SourceJournal() {
    if (fd_ >= 0)
        ::close(fd_);
}
std::unique_ptr<SourceJournal> SourceJournal::create(const std::filesystem::path& p,
                                                     const SourceConfig& c) {
    return std::unique_ptr<SourceJournal>(new SourceJournal(p, &c, TailPolicy::reject));
}
std::unique_ptr<SourceJournal> SourceJournal::open(const std::filesystem::path& p, TailPolicy t) {
    return std::unique_ptr<SourceJournal>(new SourceJournal(p, nullptr, t));
}
void SourceJournal::append(const SourceInput& input) {
    if (poisoned_)
        throw JournalError(JournalFailure::poisoned, "Source WAL poisoned; reopen");
    if (sequence_ == UINT64_MAX || input.sequence != sequence_ + 1 ||
        input.available.value < now_.value)
        throw JournalError(JournalFailure::incompatible, "Source sequence/time");
    const auto payload = encode_source_input(input);
    if (!payload)
        throw JournalError(JournalFailure::incompatible, "Source input codec");
    std::array<std::byte, max_payload + 24> b{};
    const auto total = payload.value.size + 24;
    auto frame = std::span{b}.first(total);
    put(frame, 0, payload.value.size, 4);
    put(frame, 4, static_cast<std::uint64_t>(payload.value.size) ^ UINT64_C(0xffffffff), 4);
    put(frame, 8, chain_);
    std::copy(payload.value.view().begin(), payload.value.view().end(), frame.begin() + 16);
    const auto checksum = crc64(frame.first(total - 8));
    put(frame, total - 8, checksum);
    if (offset_ > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()) - total)
        throw JournalError(JournalFailure::io, "Source offset overflow");
    try {
        write_at(fd_, frame, offset_);
        sync_file(fd_);
    } catch (...) {
        poisoned_ = true;
        throw;
    }
    offset_ += total;
    chain_ = checksum;
    sequence_ = input.sequence;
    now_ = input.available;
}
Result<SourceInput> SourceJournal::read(std::uint64_t& cursor) const {
    if (cursor == 0)
        cursor = header_;
    if (cursor == offset_)
        return {{}, Status::unavailable};
    if (cursor > offset_ || offset_ - cursor < 24)
        corrupt("Source cursor");
    std::array<std::byte, max_payload + 24> b{};
    read_at(fd_, std::span{b}.first(16), cursor);
    const auto n = get(b, 0, 4);
    if (n > max_payload || n + 24 > offset_ - cursor)
        corrupt("Source cursor length");
    auto frame = std::span{b}.first(static_cast<std::size_t>(n + 24));
    read_at(fd_, frame, cursor);
    if (get(frame, frame.size() - 8) != crc64(frame.first(frame.size() - 8)))
        corrupt("Source cursor CRC");
    auto input = decode_source_input(frame.subspan(16, static_cast<std::size_t>(n)));
    if (!input)
        corrupt("Source cursor codec");
    cursor += n + 24;
    return input;
}
std::unique_ptr<DurableRecordedRuntime>
DurableRecordedRuntime::create(const std::filesystem::path& source,
                               const std::filesystem::path& account, const SourceConfig& c) {
    auto self = std::unique_ptr<DurableRecordedRuntime>(new DurableRecordedRuntime());
    self->runtime_ = std::make_unique<RecordedRuntime>(c);
    self->source_ = SourceJournal::create(source, c);
    self->account_ = DurableSession::create(account, c.account);
    return self;
}
std::unique_ptr<DurableRecordedRuntime>
DurableRecordedRuntime::open(const std::filesystem::path& source,
                             const std::filesystem::path& account, TailPolicy policy) {
    auto self = std::unique_ptr<DurableRecordedRuntime>(new DurableRecordedRuntime());
    self->source_ = SourceJournal::open(source, policy);
    self->account_ = std::filesystem::exists(account)
                         ? DurableSession::open(account, policy)
                         : DurableSession::create(account, self->source_->config().account);
    const auto& cfg = self->source_->config();
    const auto expected = encode_config(cfg.account),
               actual = encode_config(self->account_->engine().config());
    if (!expected || !actual || expected.value.size != actual.value.size ||
        !std::equal(expected.value.view().begin(), expected.value.view().end(),
                    actual.value.view().begin()))
        throw JournalError(JournalFailure::incompatible, "Source/account configuration mismatch");
    self->runtime_ = std::make_unique<RecordedRuntime>(cfg);
    auto rebuilt = std::make_unique<SessionEngine>(cfg.account);
    const auto original_events = self->account_->engine().sequence();
    std::uint64_t source_cursor{}, account_cursor{};
    const auto core = [&]() -> const SessionEngine& { return *rebuilt; };
    const auto emit = [&](const Event& e) {
        if (e.sequence <= original_events) {
            const auto old = self->account_->read_event(account_cursor);
            const auto wire = encode_event(e);
            const auto before = old ? encode_event(old.value) : Result<EncodedEvent>{};
            if (!wire || !before || wire.value.size != before.value.size ||
                !std::equal(wire.value.view().begin(), wire.value.view().end(),
                            before.value.view().begin()))
                throw JournalError(JournalFailure::corrupt,
                                   "Regenerated native output differs from account WAL");
        } else {
            const auto committed = self->account_->append(e);
            if (!committed.committed)
                throw JournalError(JournalFailure::poisoned,
                                   "Missing account output could not be restored");
        }
        return rebuilt->apply(e);
    };
    while (true) {
        const auto input = self->source_->read(source_cursor);
        if (!input) {
            if (input.status != Status::unavailable)
                corrupt("Source replay read");
            break;
        }
        (void)self->runtime_->apply(input.value, core, emit);
    }
    if (rebuilt->sequence() != self->account_->engine().sequence() ||
        rebuilt->digest() != self->account_->engine().digest())
        throw JournalError(JournalFailure::corrupt, "Account WAL extends beyond recorded inputs");
    self->requires_boot_ = cfg.service.required;
    return self;
}
SourceOutcome DurableRecordedRuntime::append(SourceInput input) {
    if (poisoned_)
        throw JournalError(JournalFailure::poisoned, "Recorded runtime poisoned; reopen both WALs");
    if (requires_boot_ &&
        (input.kind != SourceKind::service || input.service.kind != ServiceKind::boot))
        throw JournalError(JournalFailure::incompatible,
                           "Fresh service boot required after recovery");
    if (input.sequence == 0)
        input.sequence = source_->sequence() + 1;
    // Validate canonical bytes before the commit, then execute the same value
    // that a cold decoder will see (no unpersisted C++ variant state).
    const auto encoded = encode_source_input(input);
    if (!encoded)
        throw JournalError(JournalFailure::incompatible, "Recorded input codec");
    const auto canonical = decode_source_input(encoded.value.view());
    if (!canonical)
        throw JournalError(JournalFailure::incompatible, "Recorded input canonicalization");
    try {
        source_->append(canonical.value);
        const auto core = [&]() -> const SessionEngine& { return account_->engine(); };
        const auto emit = [&](const Event& e) {
            const auto r = account_->append(e);
            if (!r.committed)
                throw JournalError(JournalFailure::poisoned, "Uncommitted account output");
            return r.outcome;
        };
        const auto result = runtime_->apply(canonical.value, core, emit);
        if (input.kind == SourceKind::service && input.service.kind == ServiceKind::boot &&
            result.source_status == Status::ok)
            requires_boot_ = false;
        return result;
    } catch (...) {
        poisoned_ = true;
        throw;
    }
}
} // namespace research
