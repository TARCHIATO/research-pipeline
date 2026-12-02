#include "research/native_archive.hpp"
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace research;
namespace nx = native_execution;
namespace nj = native_actor_journal;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejects(F f) {
    bool failed{};
    try {
        f();
    } catch (const std::exception&) {
        failed = true;
    }
    CHECK(failed);
}
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    CHECK(f.good());
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const std::filesystem::path& p, std::string_view b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << b;
    f.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
nx::ArchiveInfo physical(std::string_view b) {
    return {provenance::sha256(b), b.size()};
}
void decode_all(const std::filesystem::path& path, nx::WalInfo raw, nx::ArchiveInfo stored) {
    nx::ArchiveReader reader(path, raw, stored);
    std::array<std::byte, 16384> b{};
    for (std::uint64_t at = 0; at < reader.size();) {
        auto n = static_cast<std::size_t>(std::min<std::uint64_t>(b.size(), reader.size() - at));
        reader.read(std::span(b).first(n), at);
        at += n;
    }
    reader.finish();
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 4);
        const std::string group = argv[1];
        const auto dir =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir);
        const std::filesystem::path prior = argv[3];
        const auto path = dir / "source.wal", stored = dir / "source.wal.z";
        if (group == "capacity") {
            CHECK(nx::archived_campaign_bound < 2147483648ULL &&
                  904ULL * nx::archive_max_bytes == 947912704);
        } else if (group == "readonly" || group == "input" || group == "poll") {
            native_actor::Config cfg{};
            cfg.policy = native_actor::Policy::cash;
            native_scenario::Generator gen({native_scenario::Family::null, 0, cfg.epoch});
            std::array<native_scenario::Quote, 64> q{};
            for (auto& v : q)
                v = gen.next().value;
            auto wal = nj::Durable::create(path, cfg);
            wal->append(q);
            const auto s = wal->finish();
            const auto final = nj::final_digest(wal->view(), s);
            nx::WalInfo info{native_design::file_hash(path), wal->last_output(),
                             std::filesystem::file_size(path), wal->commands()};
            wal.reset();
            const auto archive = nx::compress_wal(path, stored, info);
            const auto before = read(stored);
            std::filesystem::remove(path);
            nx::ArchiveReader input(stored, info, archive);
            if (group == "poll") {
                auto fail = [](void*, std::uint64_t) { throw std::runtime_error("resource poll"); };
                rejects([&] {
                    nx::ArchiveReader stopped(stored, info, archive, fail, nullptr);
                    std::array<std::byte, 16> b{};
                    stopped.read(b, 0);
                });
            }
            wal = nj::Durable::verify_closed_input(input, cfg);
            CHECK(nj::final_digest(wal->view(), wal->finish()) == final &&
                  wal->view().quotes == 64);
            rejects([&] { wal->append(q); });
            CHECK(read(stored) == before && !std::filesystem::exists(path));
        } else {
            const auto inner = read(prior / "public-release/candidate-13/durable_result.bin");
            const auto w = nx::decode_wal_result(inner);
            const auto raw = read(prior / "public-release/session/wal/1-0-0-13.wal");
            write(path, raw);
            const auto info = nx::compress_wal(path, stored, w.wal);
            const auto encoded = nx::encode_archive_result(inner, info);
            const auto result = nx::decode_archive_result(encoded);
            nx::inspect_archive(stored, result);
            auto bytes = read(stored);
            if (group == "codec") {
                CHECK(nx::encode_archive_result(result.inner, result.archive) == encoded);
                auto bad = encoded;
                bad.back() ^= 1;
                rejects([&] { (void)nx::decode_archive_result(bad); });
            } else if (group == "roundtrip") {
                nx::ArchiveReader input(stored, w.wal, info);
                std::string restored(raw.size(), '\0');
                input.read(std::span(reinterpret_cast<std::byte*>(restored.data()), 16), 0);
                std::size_t at{};
                while (at < raw.size()) {
                    auto n = std::min<std::size_t>(16384, raw.size() - at);
                    input.read({reinterpret_cast<std::byte*>(restored.data() + at), n}, at);
                    at += n;
                }
                input.finish();
                CHECK(restored == raw);
                CHECK(info.bytes < nx::archive_max_bytes && info.bytes < raw.size());
            } else if (group == "window") {
                nx::ArchiveReader input(stored, w.wal, info);
                std::array<std::byte, 16384> b{};
                for (std::size_t at = 0; at < 131072; at += b.size())
                    input.read(b, at);
                rejects([&] { input.read(b, 0); });
                rejects([&] { input.read(b, input.size()); });
            } else if (group == "overflow") {
                std::string random(1200000, '\0');
                std::uint64_t state = 1;
                for (auto& c : random) {
                    state ^= state << 13;
                    state ^= state >> 7;
                    state ^= state << 17;
                    c = static_cast<char>(state & 255);
                }
                write(dir / "random", random);
                nx::WalInfo r{provenance::sha256(random), {}, random.size(), 0};
                rejects([&] { (void)nx::compress_wal(dir / "random", dir / "overflow", r); });
                CHECK(read(dir / "random") == random);
            } else if (group == "bound") {
                auto bad = info;
                bad.bytes = nx::archive_max_bytes + 1;
                rejects([&] { nx::ArchiveReader input(stored, w.wal, bad); });
            } else if (group == "header") {
                bytes[8] ^= 1;
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "truncated") {
                bytes.pop_back();
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "checksum") {
                bytes.back() ^= 1;
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "payload") {
                bytes[60] ^= 1;
                bytes.resize(bytes.size() - 32);
                nx::detail::hash(bytes, provenance::sha256(bytes));
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "dictionary") {
                auto cmf = static_cast<unsigned char>(bytes[52]);
                auto flag = (static_cast<unsigned char>(bytes[53]) | 32U) & ~31U;
                flag += (31U - ((static_cast<unsigned>(cmf) * 256U + flag) % 31U)) % 31U;
                bytes[53] = static_cast<char>(flag);
                bytes.resize(bytes.size() - 32);
                nx::detail::hash(bytes, provenance::sha256(bytes));
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "trailing") {
                bytes.insert(bytes.size() - 32, "extra");
                bytes.resize(bytes.size() - 32);
                nx::detail::hash(bytes, provenance::sha256(bytes));
                write(stored, bytes);
                rejects([&] { decode_all(stored, w.wal, physical(bytes)); });
            } else if (group == "bomb") {
                auto small = w.wal;
                small.bytes = 1024;
                std::string h = "RPAZ066\n";
                nx::detail::put(h, 1, 4);
                nx::detail::put(h, small.bytes, 8);
                nx::detail::hash(h, small.hash);
                bytes.replace(0, 52, h);
                bytes.resize(bytes.size() - 32);
                nx::detail::hash(bytes, provenance::sha256(bytes));
                write(stored, bytes);
                rejects([&] { decode_all(stored, small, physical(bytes)); });
            } else
                throw std::runtime_error("unknown group");
            CHECK(read(path) == raw);
        }
        std::filesystem::remove_all(dir);
        std::cout << "OK " << group << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
