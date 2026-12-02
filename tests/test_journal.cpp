#include "../scenarios/recovery_scenario.hpp"
#include "research/journal.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
namespace {
using namespace research;
unsigned checks{};
void check(bool x, const char* expression, int line) {
    ++checks;
    if (!x)
        throw std::runtime_error(std::string(expression) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
std::vector<std::byte> load(const std::filesystem::path& p) {
    std::ifstream input(p, std::ios::binary);
    input.exceptions(std::ios::badbit);
    std::vector<char> chars((std::istreambuf_iterator<char>(input)), {});
    std::vector<std::byte> out;
    out.reserve(chars.size());
    for (const auto c : chars)
        out.push_back(static_cast<std::byte>(c));
    return out;
}
void save(const std::filesystem::path& p, std::span<const std::byte> data) {
    std::ofstream output(p, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(reinterpret_cast<const char*>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    output.close();
}
std::uint64_t get(std::span<const std::byte> b, std::size_t at, std::size_t n = 8) {
    std::uint64_t x{};
    for (std::size_t i = 0; i < n; ++i)
        x |= static_cast<std::uint64_t>(std::to_integer<unsigned>(b[at + i])) << (8 * i);
    return x;
}
void put(std::span<std::byte> b, std::size_t at, std::uint64_t x, std::size_t n = 8) {
    for (std::size_t i = 0; i < n; ++i)
        b[at + i] = static_cast<std::byte>((x >> (8 * i)) & 255U);
}
void must_fail(const std::filesystem::path& p, JournalFailure failure,
               TailPolicy policy = TailPolicy::reject) {
    bool failed = false;
    try {
        auto session = DurableSession::open(p, policy);
    } catch (const JournalError& e) {
        failed = true;
        CHECK(e.failure() == failure);
    }
    CHECK(failed);
}
void baseline(const std::filesystem::path& root) {
    const auto events = qualification::recovery_events();
    auto session =
        DurableSession::create(root / "baseline.journal", qualification::recovery_config());
    auto reference = std::make_unique<SessionEngine>(qualification::recovery_config());
    for (const auto& e : events) {
        const auto a = session->append(e);
        const auto b = reference->apply(e);
        CHECK(a.committed && a.outcome.consumed && a.outcome.digest == b.digest &&
              a.outcome.status == b.status);
    }
    CHECK(session->engine().account().position.value == 4);
    CHECK(session->engine().account().cash.value ==
          qualification::recovery_config().initial_cash.value - 400 * money_scale - 4000);
    const auto size = std::filesystem::file_size(root / "baseline.journal");
    CHECK(session->append(events.back()).outcome.status == Status::duplicate);
    CHECK(std::filesystem::file_size(root / "baseline.journal") == size);
    Event malformed{};
    malformed.sequence = events.size() + 1;
    malformed.available = {214};
    malformed.kind = EventKind::submit;
    malformed.order.side = static_cast<Side>(255);
    CHECK(!session->append(malformed).committed &&
          std::filesystem::file_size(root / "baseline.journal") == size);
    auto invalid = events.back();
    invalid.sequence += 2;
    CHECK(!session->append(invalid).committed && session->engine().sequence() == events.size());
    must_fail(root / "baseline.journal", JournalFailure::locked);
    const auto digest = session->engine().digest();
    session.reset();
    auto recovered = DurableSession::open(root / "baseline.journal");
    CHECK(recovered->engine().digest() == digest && recovered->recovery().events == events.size());
    CHECK(recovered->engine().account().fill_count == 3);
}
void truncation(const std::filesystem::path& root) {
    const auto original = load(root / "baseline.journal");
    std::size_t start = static_cast<std::size_t>(get(original, 8, 4)), last = start;
    while (start < original.size()) {
        last = start;
        start += static_cast<std::size_t>(get(original, start, 4)) + 24;
    }
    CHECK(start == original.size());
    const auto events = qualification::recovery_events();
    auto prefix = std::make_unique<SessionEngine>(qualification::recovery_config());
    for (std::size_t n = 0; n + 1 < events.size(); ++n)
        CHECK(prefix->apply(events[n]).consumed);
    for (std::size_t n = 1; n < original.size() - last; ++n) {
        const auto path = root / ("truncated-" + std::to_string(n) + ".journal");
        save(path, std::span{original}.first(last + n));
        must_fail(path, JournalFailure::truncated);
        auto restored = DurableSession::open(path, TailPolicy::truncate_incomplete);
        CHECK(restored->recovery().truncated_bytes == n &&
              restored->engine().digest() == prefix->digest());
        CHECK(std::filesystem::file_size(path) == last);
        CHECK(restored->append(events.back()).committed);
        restored.reset();
        CHECK(load(path) == original);
    }
    auto incomplete = root / "incomplete-header.journal";
    save(incomplete, std::span{original}.first(10));
    must_fail(incomplete, JournalFailure::truncated, TailPolicy::truncate_incomplete);
}
void corruption(const std::filesystem::path& root) {
    const auto original = load(root / "baseline.journal");
    const auto header = static_cast<std::size_t>(get(original, 8, 4));
    auto bytes = original;
    bytes[header + 19] ^= std::byte{1};
    const auto path = root / "bad-checksum.journal";
    save(path, bytes);
    must_fail(path, JournalFailure::corrupt, TailPolicy::truncate_incomplete);
    CHECK(load(path) == bytes);
    bytes = original;
    put(bytes, header, 5000, 4);
    save(root / "bad-length.journal", bytes);
    must_fail(root / "bad-length.journal", JournalFailure::corrupt,
              TailPolicy::truncate_incomplete);
    bytes = original;
    bytes[header] ^= std::byte{1};
    save(root / "bad-length-complement.journal", bytes);
    must_fail(root / "bad-length-complement.journal", JournalFailure::corrupt,
              TailPolicy::truncate_incomplete);
    bytes = original;
    bytes[16] ^= std::byte{1};
    put(bytes, header - 8, crc64(std::span{bytes}.first(header - 8)));
    save(root / "other-build.journal", bytes);
    must_fail(root / "other-build.journal", JournalFailure::incompatible);
    bytes = original;
    bytes[80] ^= std::byte{1};
    put(bytes, header - 8, crc64(std::span{bytes}.first(header - 8)));
    save(root / "other-compilation.journal", bytes);
    must_fail(root / "other-compilation.journal", JournalFailure::incompatible);
    bytes = original;
    const auto first_length = static_cast<std::size_t>(get(bytes, header, 4)) + 24;
    bytes[header + 8] ^= std::byte{1};
    put(bytes, header + first_length - 8,
        crc64(std::span{bytes}.subspan(header, first_length - 8)));
    save(root / "bad-chain.journal", bytes);
    must_fail(root / "bad-chain.journal", JournalFailure::corrupt);
    bytes = original;
    const auto decoded = decode_event(std::span{bytes}.subspan(header + 16, first_length - 24));
    CHECK(decoded);
    auto event = decoded.value;
    event.sequence = 2;
    const auto encoded = encode_event(event);
    CHECK(encoded);
    std::copy(encoded.value.view().begin(), encoded.value.view().end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(header + 16));
    put(bytes, header + first_length - 8,
        crc64(std::span{bytes}.subspan(header, first_length - 8)));
    save(root / "bad-sequence.journal", bytes);
    must_fail(root / "bad-sequence.journal", JournalFailure::corrupt);
}
void crash(const std::filesystem::path& root) {
    const auto path = root / "process-exit.journal";
    const auto child = ::fork();
    CHECK(child >= 0);
    if (child == 0) {
        try {
            auto session = DurableSession::create(path, qualification::recovery_config());
            const auto events = qualification::recovery_events();
            for (std::size_t n = 0; n < 7; ++n)
                if (!session->append(events[n]).committed)
                    ::_exit(2);
            ::_exit(73); // no destructors, no graceful close
        } catch (...) {
            ::_exit(3);
        }
    }
    int status{};
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 73);
    auto session = DurableSession::open(path);
    CHECK(session->engine().sequence() == 7);
    CHECK(session->engine().account().position.value == 3 &&
          session->engine().account().pending_buy.value == 3);
    CHECK(session->engine().last_outcome().unresolved_cancels == 1);
    const auto events = qualification::recovery_events();
    for (std::size_t n = 7; n < events.size(); ++n)
        CHECK(session->append(events[n]).committed);
    auto reference = std::make_unique<SessionEngine>(qualification::recovery_config());
    for (const auto& e : events)
        CHECK(reference->apply(e).consumed);
    CHECK(session->engine().digest() == reference->digest());
}
void transmission_boundaries(const std::filesystem::path& root) {
    const auto events = qualification::recovery_events();
    for (std::size_t boundary = 2; boundary <= 4; ++boundary) {
        const auto path = root / ("delivery-boundary-" + std::to_string(boundary) + ".journal");
        auto session = DurableSession::create(path, qualification::recovery_config());
        for (std::size_t n = 0; n < boundary; ++n)
            CHECK(session->append(events[n]).committed);
        session.reset();
        session = DurableSession::open(path);
        std::size_t unknown{}, working{};
        bool transmitted = false;
        session->engine().for_each_unconfirmed_order(
            [&](const OrderRequest& r, bool sent) noexcept {
                ++unknown;
                transmitted = sent;
                CHECK(r.id == 1);
            });
        session->engine().for_each_working_order(
            [&](const OrderRecord& o, const OrderDelivery&) noexcept {
                ++working;
                CHECK(o.request.id == 1);
            });
        CHECK(working == 1 && unknown == (boundary == 4 ? 0 : 1));
        if (boundary < 4)
            CHECK(transmitted == (boundary == 3));
        CHECK(session->engine().last_outcome().unconfirmed_orders == unknown);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("Expected qualification directory");
        const auto root =
            std::filesystem::path(argv[1]) / std::to_string(static_cast<long long>(::getpid()));
        if (!std::filesystem::create_directories(root))
            throw std::runtime_error("Test directory already exists");
        baseline(root);
        truncation(root);
        corruption(root);
        crash(root);
        transmission_boundaries(root);
        std::cout << "journal: " << checks << " checks passed; artifacts " << root << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
