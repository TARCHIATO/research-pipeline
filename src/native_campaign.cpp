#include "research/native_campaign.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research::native_campaign {
namespace {
constexpr std::size_t header_size = 205, record_size = 109;
constexpr std::uint32_t none = 2196;
[[noreturn]] void bad(const char* m) {
    throw JournalError(JournalFailure::corrupt, m);
}
[[noreturn]] void io(const char* m) {
    throw JournalError(JournalFailure::io, std::string(m) + ": " + std::strerror(errno));
}
bool nonzero(Digest d) noexcept {
    return std::any_of(d.begin(), d.end(), [](auto x) { return x != 0; });
}
Digest hash(std::span<const std::byte> b) noexcept {
    return provenance::sha256({reinterpret_cast<const char*>(b.data()), b.size()});
}
Digest parse(std::string_view s) {
    if (s.size() != 64)
        bad("campaign digest length");
    Digest d{};
    for (std::size_t i = 0; i < 32; ++i) {
        const auto digit = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        };
        const auto a = digit(s[2 * i]), b = digit(s[2 * i + 1]);
        if (a < 0 || b < 0)
            bad("campaign digest syntax");
        d[i] = static_cast<std::uint8_t>(16 * a + b);
    }
    return d;
}
void put(std::span<std::byte> b, std::size_t at, std::uint64_t v, std::size_t n = 8) {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>(v >> (8 * i));
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) {
    std::uint64_t v{};
    for (std::size_t i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return v;
}
void put_digest(std::span<std::byte> b, std::size_t at, Digest d) {
    for (std::size_t i = 0; i < 32; ++i)
        b[at + i] = static_cast<std::byte>(d[i]);
}
Digest get_digest(std::span<const std::byte> b, std::size_t at) {
    Digest d{};
    for (std::size_t i = 0; i < 32; ++i)
        d[i] = std::to_integer<std::uint8_t>(b[at + i]);
    return d;
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            io("campaign fsync");
}
void directory(const std::filesystem::path& p) {
    const auto fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        io("campaign directory");
    try {
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}
void write_at(int fd, std::span<const std::byte> b, std::uint64_t at) {
    std::size_t done{};
    while (done < b.size()) {
        auto n = ::pwrite(fd, b.data() + done, b.size() - done, static_cast<off_t>(at + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("campaign write");
        }
        if (!n)
            io("campaign zero write");
        done += static_cast<std::size_t>(n);
    }
}
void read_at(int fd, std::span<std::byte> b, std::uint64_t at) {
    std::size_t done{};
    while (done < b.size()) {
        auto n = ::pread(fd, b.data() + done, b.size() - done, static_cast<off_t>(at + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("campaign read");
        }
        if (!n)
            throw JournalError(JournalFailure::truncated, "campaign EOF");
        done += static_cast<std::size_t>(n);
    }
}
std::uint32_t index(Case c) {
    if (!valid(c))
        bad("campaign case");
    std::uint32_t f{};
    for (unsigned k = 0; k < c.family; ++k)
        f += (native_design::mask(c.cohort) >> k) & 1U;
    const auto ordinal = f * native_design::per_family(c.cohort) + c.ordinal;
    return c.cohort == Cohort::train
               ? ordinal
               : (c.cohort == Cohort::validation ? 12U : 532U) + 13U * ordinal + c.candidate - 1;
}
void transition(State& s, std::uint8_t kind, Case c, Digest artifact) {
    const auto i = index(c), cohort = static_cast<unsigned>(c.cohort);
    if (s.stopped || s.abandoned)
        bad("campaign stopped");
    if (kind == 1) {
        constexpr std::array<unsigned, 3> limits{12, 520, 384};
        if (nonzero(artifact) || s.pending != none || s.tickets[i] ||
            s.issued[cohort] >= limits[cohort])
            bad("campaign ticket already consumed, pending or budget");
        s.pending = i;
        s.tickets[i] = 1;
        ++s.issued[cohort];
    } else if (kind == 2 || kind == 3) {
        if (!nonzero(artifact) || s.pending != i || s.tickets[i] != 1)
            bad("campaign terminal ticket");
        s.pending = none;
        s.tickets[i] = kind;
        if (kind == 2)
            ++s.completed[cohort];
        else
            s.stopped = true;
    } else
        bad("campaign record kind");
    ++s.sequence;
}
Digest key(Digest external, Case c) {
    const auto root = provenance::sha256("RPNATIVE060_PUBLIC_FIXTURE_NOT_RESERVED");
    std::string b = "RPNATIVECASE060\n" + provenance::hex(external) + "\n" +
                    std::to_string(static_cast<unsigned>(c.cohort)) + " " +
                    std::to_string(c.family) + " " + std::to_string(c.ordinal) + "\n";
    b.append(reinterpret_cast<const char*>(root.data()), root.size());
    return provenance::sha256(b);
}
std::array<std::byte, header_size> header(Digest external) {
    std::array<std::byte, header_size> b{};
    constexpr std::string_view magic = "RPCA061\n";
    for (std::size_t i = 0; i < 8; ++i)
        b[i] = static_cast<std::byte>(magic[i]);
    put(b, 8, 1, 4);
    put(b, 12, 0, 1);
    put_digest(b, 13, external);
    put_digest(b, 45, parse(source_hash));
    put_digest(b, 77, parse(build_contract_hash));
    put_digest(b, 109, provenance::sha256(contract));
    const auto root = provenance::sha256("RPNATIVE060_PUBLIC_FIXTURE_NOT_RESERVED");
    put_digest(b, 141,
               provenance::sha256({reinterpret_cast<const char*>(root.data()), root.size()}));
    put_digest(b, 173, hash(std::span(b).first(173)));
    return b;
}
} // namespace
bool valid(Case c) noexcept {
    return static_cast<unsigned>(c.cohort) < 3 &&
           static_cast<bool>(native_design::epoch(c.cohort, c.family, c.ordinal)) &&
           (c.cohort == Cohort::train ? c.candidate == 0 : c.candidate >= 1 && c.candidate <= 13);
}
Digest Generator::consume(Ticket& t) {
    if (!t.live_)
        bad("campaign moved or consumed capability");
    t.live_ = false;
    return t.key_;
}
Generator::Generator(Ticket&& t)
    : generator_({static_cast<native_scenario::Family>(t.case_.family), t.case_.ordinal,
                  native_design::epoch(t.case_.cohort, t.case_.family, t.case_.ordinal).value},
                 consume(t)) {}
Generator::Generator(native_scenario::PublicId id, Digest k) : generator_(id, k) {}
Generator Generator::public_conformance(native_scenario::PublicId id) {
    return Generator(id, native_scenario::public_key(id));
}
Ledger::Ledger(const std::filesystem::path& dir, const std::filesystem::path& frozen,
               Digest external, bool create)
    : external_(external) {
    const auto d = native_design::load(frozen, external);
    if (d.role != native_design::Role::public_fixture)
        throw JournalError(JournalFailure::incompatible,
                           "061 accepts public fixture role only; reserved activation unavailable");
    const auto parent = dir.parent_path().empty() ? std::filesystem::path(".") : dir.parent_path();
    if (create) {
        if (!std::filesystem::create_directory(dir))
            io("campaign new directory required");
        if (::chmod(dir.c_str(), 0700) != 0)
            io("campaign directory mode");
    }
    if (std::filesystem::is_symlink(dir) || !std::filesystem::is_directory(dir))
        bad("campaign directory type");
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.path().filename() != "journal.bin" && e.path().filename() != ".DS_Store")
            bad("campaign unexpected file");
    fd_ = ::open((dir / "journal.bin").c_str(),
                 O_RDWR | O_NOFOLLOW | O_CLOEXEC | (create ? (O_CREAT | O_EXCL) : 0), 0600);
    if (fd_ < 0)
        io("campaign open");
    try {
        if (::flock(fd_, LOCK_EX | LOCK_NB) != 0)
            io("campaign exclusive lock");
        struct stat st{};
        if (::fstat(fd_, &st) != 0)
            io("campaign stat");
        if (!S_ISREG(st.st_mode) || (st.st_mode & 077) != 0 || st.st_nlink != 1 ||
            st.st_uid != ::getuid())
            bad("campaign journal ownership/type");
        const auto expected = header(external);
        if (create) {
            write_at(fd_, expected, 0);
            sync(fd_);
            directory(dir);
            directory(parent);
            chain_ = get_digest(expected, 173);
        } else {
            if (st.st_size < static_cast<off_t>(header_size))
                throw JournalError(JournalFailure::truncated, "campaign header incomplete");
            const auto bytes = static_cast<std::uint64_t>(st.st_size);
            if (bytes > header_size + 1832 * record_size || (bytes - header_size) % record_size)
                throw JournalError(JournalFailure::truncated,
                                   "campaign partial or oversized records");
            std::array<std::byte, header_size> actual{};
            read_at(fd_, actual, 0);
            if (actual != expected)
                throw JournalError(JournalFailure::incompatible, "campaign header binding");
            chain_ = get_digest(actual, 173);
            for (std::uint64_t at = header_size; at < bytes; at += record_size) {
                std::array<std::byte, record_size> b{};
                read_at(fd_, b, at);
                if (get(b, 0) != state_.sequence + 1 || get_digest(b, 45) != chain_ ||
                    get_digest(b, 77) != hash(std::span(b).first(77)))
                    bad("campaign record hash/sequence");
                Case c{static_cast<Cohort>(get(b, 9, 1)), static_cast<std::uint32_t>(get(b, 10, 1)),
                       static_cast<std::uint32_t>(get(b, 11, 1)),
                       static_cast<std::uint32_t>(get(b, 12, 1))};
                transition(state_, static_cast<std::uint8_t>(get(b, 8, 1)), c, get_digest(b, 13));
                chain_ = get_digest(b, 77);
            }
            if (state_.pending != none) {
                state_.abandoned = true;
                state_.stopped = true;
            }
        }
    } catch (...) {
        ::close(fd_);
        fd_ = -1;
        throw;
    }
}
Ledger::~Ledger() {
    if (fd_ >= 0)
        ::close(fd_);
}
std::unique_ptr<Ledger> Ledger::create_fixture(const std::filesystem::path& d,
                                               const std::filesystem::path& f, Digest e) {
    return std::unique_ptr<Ledger>(new Ledger(d, f, e, true));
}
std::unique_ptr<Ledger> Ledger::open_fixture(const std::filesystem::path& d,
                                             const std::filesystem::path& f, Digest e) {
    return std::unique_ptr<Ledger>(new Ledger(d, f, e, false));
}
void Ledger::append(std::uint8_t kind, Case c, Digest artifact) {
    if (poisoned_)
        io("campaign poisoned writer");
    auto next = state_;
    transition(next, kind, c, artifact);
    std::array<std::byte, record_size> b{};
    put(b, 0, next.sequence);
    put(b, 8, kind, 1);
    put(b, 9, static_cast<unsigned>(c.cohort), 1);
    put(b, 10, c.family, 1);
    put(b, 11, c.ordinal, 1);
    put(b, 12, c.candidate, 1);
    put_digest(b, 13, artifact);
    put_digest(b, 45, chain_);
    put_digest(b, 77, hash(std::span(b).first(77)));
    try {
        write_at(fd_, b, header_size + state_.sequence * record_size);
        sync(fd_);
    } catch (...) {
        poisoned_ = true;
        throw;
    }
    state_ = next;
    chain_ = get_digest(b, 77);
}
Ticket Ledger::issue(Case c) {
    append(1, c, {});
    return Ticket(c, key(external_, c));
}
void Ledger::complete(Case c, Digest artifact) {
    append(2, c, artifact);
}
void Ledger::fail(Case c, Digest artifact) {
    append(3, c, artifact);
}
} // namespace research::native_campaign
