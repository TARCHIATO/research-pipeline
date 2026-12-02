#include "research/native_campaign.hpp"
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <type_traits>
#include <unistd.h>
using namespace research;
namespace nc = native_campaign;
namespace nd = native_design;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejects(F f) {
    bool ok{};
    try {
        f();
    } catch (const JournalError&) {
        ok = true;
    }
    CHECK(ok);
}
std::vector<std::byte> read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), {}};
    std::vector<std::byte> v(b.size());
    for (std::size_t i = 0; i < b.size(); ++i)
        v[i] = static_cast<std::byte>(b[i]);
    return v;
}
void write(const std::filesystem::path& p, const std::vector<std::byte>& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    CHECK(f.good());
}
void rehash(std::vector<std::byte>& b) {
    auto h = provenance::sha256({reinterpret_cast<const char*>(b.data() + 205), 77});
    for (std::size_t i = 0; i < 32; ++i)
        b[282 + i] = static_cast<std::byte>(h[i]);
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 5);
        const std::string g = argv[1];
        const auto dir = std::filesystem::path(argv[2]) / (g + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir);
        const std::filesystem::path frozen = argv[3], reserved = argv[4];
        const auto external = nd::file_hash(frozen / "design.txt");
        const auto artifact =
            provenance::sha256("public scalar completion control, not economic output");
        const nc::Case c{nd::Cohort::reserved, 0, 0, 1};
        auto other = c;
        other.candidate = 2;
        static_assert(!std::is_copy_constructible_v<nc::Ticket> &&
                      !std::is_copy_constructible_v<nc::Generator> &&
                      !std::is_move_constructible_v<nc::Generator>);
        if (g == "identity") {
            CHECK(nc::valid(c));
            CHECK(!nc::valid({nd::Cohort::train, 0, 0, 1}));
            CHECK(nc::valid({nd::Cohort::train, 2, 3, 0}));
            CHECK(!nc::valid({nd::Cohort::train, 3, 0, 0}));
            CHECK(!nc::valid({nd::Cohort::validation, 4, 0, 1}));
            CHECK(!nc::valid({nd::Cohort::reserved, 0, 16, 1}));
            CHECK(!nc::valid({static_cast<nd::Cohort>(3), 0, 0, 1}));
        } else if (g == "reserved" || g == "external") {
            if (g == "reserved")
                rejects([&] {
                    (void)nc::Ledger::create_fixture(dir / "bank", reserved,
                                                     nd::file_hash(reserved / "design.txt"));
                });
            else {
                auto wrong = external;
                wrong[0] ^= 1;
                rejects([&] { (void)nc::Ledger::create_fixture(dir / "bank", frozen, wrong); });
            }
            CHECK(!std::filesystem::exists(dir / "bank"));
        } else if (g == "crash") {
            const auto pid = ::fork();
            CHECK(pid >= 0);
            if (!pid) {
                try {
                    auto l = nc::Ledger::create_fixture(dir / "bank", frozen, external);
                    (void)l->issue(c);
                    ::_exit(77);
                } catch (...) {
                    ::_exit(78);
                }
            }
            int status{};
            CHECK(::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
                  WEXITSTATUS(status) == 77);
            auto l = nc::Ledger::open_fixture(dir / "bank", frozen, external);
            CHECK(l->state().abandoned && l->state().stopped && l->state().sequence == 1);
            const auto before = read(dir / "bank/journal.bin");
            rejects([&] { (void)l->issue(c); });
            rejects([&] { l->complete(c, artifact); });
            CHECK(before == read(dir / "bank/journal.bin"));
        } else if (g == "conformance") {
            ns::PublicId id{ns::Family::adverse_gap, 3, {1000000000}};
            ns::Generator old(id);
            auto adapted = nc::Generator::public_conformance(id);
            for (unsigned i = 0; i < ns::total; ++i) {
                auto a = old.next(), b = adapted.next();
                CHECK(a && b && a.value == b.value &&
                      old.evaluator_truth() == adapted.evaluator_truth());
            }
            CHECK(!adapted.next());
        } else {
            auto l = nc::Ledger::create_fixture(dir / "bank", frozen, external);
            if (g == "capability" || g == "move") {
                auto t = l->issue(c);
                const auto h = t.key_commitment();
                auto moved = std::move(t);
                rejects([&] { nc::Generator bad(std::move(t)); });
                nc::Generator generator(std::move(moved));
                CHECK(generator.position() == 0 && generator.next());
                rejects([&] { nc::Generator bad(std::move(moved)); });
                l->complete(c, artifact);
                auto second = l->issue(other);
                CHECK(h == second.key_commitment());
                l->complete(other, artifact);
                auto third = c;
                third.ordinal = 1;
                auto changed = l->issue(third);
                CHECK(h != changed.key_commitment());
                l->fail(third, artifact);
            } else if (g == "duplicate" || g == "pending" || g == "terminal" || g == "failed") {
                (void)l->issue(c);
                rejects([&] { (void)l->issue(other); });
                rejects([&] { l->complete(other, artifact); });
                rejects([&] { l->complete(c, {}); });
                if (g == "failed") {
                    l->fail(c, artifact);
                    CHECK(l->state().stopped);
                    rejects([&] { (void)l->issue(other); });
                } else {
                    l->complete(c, artifact);
                    const auto before = read(dir / "bank/journal.bin");
                    rejects([&] { (void)l->issue(c); });
                    CHECK(l->state().sequence == 2 && before == read(dir / "bank/journal.bin"));
                }
            } else if (g == "reopened" || g == "orphan" || g == "lock") {
                if (g == "lock")
                    rejects(
                        [&] { (void)nc::Ledger::open_fixture(dir / "bank", frozen, external); });
                (void)l->issue(c);
                if (g != "orphan")
                    l->complete(c, artifact);
                const auto state = l->state();
                l.reset();
                l = nc::Ledger::open_fixture(dir / "bank", frozen, external);
                if (g == "orphan") {
                    CHECK(l->state().abandoned && l->state().stopped);
                    rejects([&] { (void)l->issue(other); });
                } else
                    CHECK(l->state() == state);
            } else if (g == "budget") {
                for (unsigned f = 0; f < 8; ++f)
                    for (unsigned n = 0; n < 16; ++n)
                        for (auto id : {1U, 2U, 13U}) {
                            const nc::Case v{nd::Cohort::reserved, f, n, id};
                            (void)l->issue(v);
                            l->complete(v, artifact);
                        }
                CHECK(l->state().issued[2] == 384 && l->state().completed[2] == 384);
                auto next = c;
                next.candidate = 3;
                const auto before = read(dir / "bank/journal.bin");
                rejects([&] { (void)l->issue(next); });
                CHECK(before == read(dir / "bank/journal.bin"));
            } else {
                (void)l->issue(c);
                l.reset();
                auto bytes = read(dir / "bank/journal.bin");
                CHECK(bytes.size() == 314);
                if (g == "header")
                    bytes[0] ^= std::byte{1};
                else if (g == "truncation")
                    bytes.pop_back();
                else if (g == "corruption")
                    bytes[218] ^= std::byte{1};
                else if (g == "chain") {
                    bytes[250] ^= std::byte{1};
                    rehash(bytes);
                } else if (g == "semantic") {
                    bytes[217] = std::byte{0};
                    rehash(bytes);
                } else if (g == "symlink") {
                    std::filesystem::rename(dir / "bank/journal.bin", dir / "original.bin");
                    std::filesystem::create_symlink(dir / "original.bin", dir / "bank/journal.bin");
                } else if (g == "extra")
                    write(dir / "bank/unexpected.bin", {});
                else
                    CHECK(false);
                if (g != "symlink" && g != "extra")
                    write(dir / "bank/journal.bin", bytes);
                const auto before =
                    nd::file_hash(g == "symlink" ? dir / "original.bin" : dir / "bank/journal.bin");
                rejects([&] { (void)nc::Ledger::open_fixture(dir / "bank", frozen, external); });
                CHECK(before == nd::file_hash(g == "symlink" ? dir / "original.bin"
                                                             : dir / "bank/journal.bin"));
            }
        }
        std::filesystem::remove_all(dir);
        std::cout << "OK " << g << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
