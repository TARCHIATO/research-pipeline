#include "research/build.hpp"
#include "research/native_wal_result.hpp"
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research::native_execution {
namespace {
[[noreturn]] void bad() {
    throw JournalError(JournalFailure::corrupt, "wal065 file/grammar/binding");
}
struct File : native_actor_journal::ClosedInput {
    int fd{-1};
    std::uint64_t length{};
    explicit File(const std::filesystem::path& p) {
        fd = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0)
            bad();
        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_nlink != 1 ||
            st.st_uid != ::getuid() || (st.st_mode & 077) != 0 ||
            ::flock(fd, LOCK_SH | LOCK_NB) != 0) {
            ::close(fd);
            fd = -1;
            bad();
        }
        length = static_cast<std::uint64_t>(st.st_size);
    }
    ~File() {
        if (fd >= 0)
            ::close(fd);
    }
    std::uint64_t size() const noexcept override {
        return length;
    }
    void finish() override {}
    void read(std::span<std::byte> b, std::uint64_t at) override {
        if (at > length || b.size() > length - at)
            bad();
        std::size_t n{};
        while (n < b.size()) {
            auto got = ::pread(fd, b.data() + n, b.size() - n, static_cast<off_t>(at + n));
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                bad();
            n += static_cast<std::size_t>(got);
        }
    }
};
std::uint64_t get(std::span<const std::byte> b, std::size_t at, unsigned n = 8) {
    if (at + n > b.size())
        bad();
    std::uint64_t v{};
    for (unsigned i = 0; i < n; ++i)
        v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (i * 8);
    return v;
}
std::string_view view(std::span<const std::byte> b) {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}
Digest hash(std::span<const std::byte> b) {
    return provenance::sha256(view(b));
}
Digest digest(std::span<const std::byte> b, std::size_t at) {
    if (at + 32 > b.size())
        bad();
    Digest d{};
    for (std::size_t i = 0; i < 32; ++i)
        d[i] = std::to_integer<std::uint8_t>(b[at + i]);
    return d;
}
void update(provenance::Sha256& h, std::span<const std::byte> b) {
    if (h.update({reinterpret_cast<const std::uint8_t*>(b.data()), b.size()}) != Status::ok)
        bad();
}
} // namespace
void inspect_wal_input(native_actor_journal::ClosedInput& input, const WalResult& result) {
    const auto& p = result.result.proof;
    const auto file_size = input.size();
    std::uint64_t at{};
    const auto read_next = [&](std::span<std::byte> b) {
        input.read(b, at);
        at += b.size();
    };
    if (file_size != result.wal.bytes || file_size > wal_max_bytes)
        bad();
    std::array<std::byte, 32768> header{};
    read_next(std::span(header).first(16));
    auto length = get(header, 12, 4);
    if (length != 333 + result.result.source_config.size() || length > header.size())
        bad();
    read_next(std::span(header).subspan(16, static_cast<std::size_t>(length - 16)));
    auto h = std::span(header).first(static_cast<std::size_t>(length));
    auto text = view(h);
    const auto candidate = native_design::candidates()[p.id.candidate - 1];
    const auto policy = candidate.policy == native_design::Policy::cash ? native_actor::Policy::cash
                        : candidate.policy == native_design::Policy::learned
                            ? native_actor::Policy::learned
                            : native_actor::Policy::tracking;
    const auto source_size = result.result.source_config.size();
    if (text.substr(0, 8) != "RPACT058" || get(h, 8, 4) != 1 ||
        text.substr(16, 64) != provenance::hex(p.source) ||
        text.substr(80, 64) != provenance::hex(p.build) ||
        digest(h, 144) != provenance::sha256(native_actor_journal::contract) ||
        get(h, 176, 1) != static_cast<unsigned>(policy) ||
        get(h, 177) != static_cast<std::uint64_t>(candidate.limit.value) ||
        get(h, 185) != p.epoch.value || get(h, 193, 1) != 1 ||
        get(h, 194, 1) != static_cast<unsigned>(native_evaluator::Endpoint::scheduled) ||
        get(h, 195, 4) != source_size ||
        text.substr(199, source_size) != result.result.source_config ||
        text.substr(199 + source_size, 33) != result.result.finance_config ||
        text.substr(232 + source_size, 69) != result.result.eval_config ||
        hash(h.first(h.size() - 32)) != digest(h, h.size() - 32))
        bad();
    provenance::Sha256 whole, quotes;
    update(whole, h);
    auto chain = digest(h, h.size() - 32);
    std::uint64_t count{};
    std::array<std::byte, 11 + 256 * 73 + 72> frame{};
    for (std::uint64_t command = 1; command <= wal_commands; ++command) {
        for (unsigned half = 0; half < 2; ++half) {
            read_next(std::span(frame).first(8));
            auto n = get(frame, 0, 4);
            if ((n ^ get(frame, 4, 4)) != 0xffffffffULL || n < 11 || n > 11 + 256 * 73)
                bad();
            auto raw = std::span(frame).first(static_cast<std::size_t>(n + 72));
            read_next(raw.subspan(8));
            if (digest(raw, 8) != chain || get(raw, 40) != command ||
                hash(raw.first(raw.size() - 32)) != digest(raw, raw.size() - 32))
                bad();
            chain = digest(raw, raw.size() - 32);
            update(whole, raw);
            auto kind = get(raw, 48, 1), amount = get(raw, 49, 2);
            auto payload = raw.subspan(51, static_cast<std::size_t>(n - 11));
            if (half == 1) {
                if (kind != 3 || amount || payload.size() != 32 ||
                    (command == wal_commands && digest(payload, 0) != result.wal.last_output))
                    bad();
            } else if (command == wal_commands) {
                if (kind != 2 || amount || !payload.empty())
                    bad();
            } else {
                auto expected = std::min<std::uint64_t>(256, native_scenario::total - count);
                if (kind != 1 || amount != expected || payload.size() != 73 * amount)
                    bad();
                for (std::uint64_t i = 0; i < amount; ++i) {
                    auto q = native_scenario::decode(
                        payload.subspan(static_cast<std::size_t>(i * 73), 73));
                    if (!q || q.value.tick != count + i ||
                        q.value.event.value != p.epoch.value + (count + i) * 1000000 ||
                        q.value.available.value != q.value.event.value + 205)
                        bad();
                }
                update(quotes, payload);
                count += amount;
            }
        }
    }
    if (at != file_size || count != native_scenario::total || quotes.finish() != p.quote_hash ||
        whole.finish() != result.wal.hash)
        bad();
    input.finish();
}
void inspect_wal(const std::filesystem::path& path, const WalResult& result) {
    File f(path);
    inspect_wal_input(f, result);
}
} // namespace research::native_execution
