#include "research/native_trace.hpp"
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace research;
namespace tr = native_trace;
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
void write(const std::filesystem::path& p, std::string_view s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
    f.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 3);
        const std::string group = argv[1];
        const auto dir =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir);
        CHECK(::chmod(dir.c_str(), 0700) == 0);
        const auto path = dir / "stream.gz";
        if (group == "capacity") {
            CHECK(tr::traced_campaign_bound < 2147483648ULL &&
                  tr::retained_max_bytes == 128ULL * 1024 * 1024 &&
                  tr::export_max_bytes == 8ULL * 1024 * 1024);
        } else if (group == "raw_limit" || group == "physical_limit" || group == "poll") {
            tr::WriteBudget b;
            if (group == "raw_limit")
                b.raw_limit = 3;
            if (group == "physical_limit")
                b.compressed_limit = 10;
            tr::Poll poll =
                group == "poll"
                    ? +[](void*, std::uint64_t) { throw std::runtime_error("poll stop"); }
                    : nullptr;
            tr::GzipBuffer buffer(path, b, poll);
            std::ostream out(&buffer);
            out << "four";
            rejects([&] { (void)buffer.finish(); });
            CHECK(buffer.failed());
            CHECK(std::filesystem::file_size(path) <= b.compressed_limit);
        } else if (group == "exclusive" || group == "symlink" || group == "hardlink") {
            write(path, "existing");
            tr::WriteBudget b;
            rejects([&] { tr::GzipBuffer x(path, b); });
            CHECK(read(path) == "existing");
            if (group != "exclusive") {
                const auto link = dir / "link.gz";
                if (group == "symlink")
                    std::filesystem::create_symlink(path, link);
                else
                    std::filesystem::create_hard_link(path, link);
                tr::StreamInfo s{8, 8, provenance::sha256("existing"),
                                 provenance::sha256("existing")};
                rejects([&] { tr::verify_stream(link, s); });
                CHECK(read(path) == "existing");
            }
        } else {
            std::string input;
            if (group != "empty")
                for (unsigned i = 0; i < 40000; ++i)
                    input += static_cast<char>((i * 7919U) % 251U);
            tr::WriteBudget budget;
            tr::StreamInfo info;
            {
                tr::GzipBuffer buffer(path, budget);
                std::ostream out(&buffer);
                if (group == "chunks")
                    for (char c : input)
                        out.put(c);
                else
                    out.write(input.data(), static_cast<std::streamsize>(input.size()));
                CHECK(out.good());
                info = buffer.finish();
                CHECK(!buffer.failed());
                if (group == "double_finish")
                    rejects([&] { (void)buffer.finish(); });
            }
            CHECK(info.raw == input.size() && info.raw_sha == provenance::sha256(input) &&
                  info.compressed == budget.compressed && info.raw == budget.raw);
            tr::verify_stream(path, info);
            const auto original = read(path);
            CHECK(static_cast<unsigned char>(original[0]) == 31 &&
                  original.substr(4, 4) == std::string(4, '\0'));
            if (group == "codec" || group == "receipt" || group == "inventory") {
                tr::Receipt receipt{};
                receipt.id = {native_design::Cohort::validation, 0, 0, 13};
                receipt.case_result = provenance::sha256("case");
                receipt.source = provenance::sha256("source");
                receipt.build = provenance::sha256("build");
                receipt.format = provenance::sha256(tr::format_contract);
                receipt.streams = {info, info, info};
                const auto bytes = tr::encode_receipt(receipt);
                CHECK(bytes.size() == tr::receipt_bytes &&
                      tr::encode_receipt(tr::decode_receipt(bytes)) == bytes);
                if (group == "codec") {
                    auto bad = bytes;
                    bad.back() ^= 1;
                    rejects([&] { (void)tr::decode_receipt(bad); });
                    receipt.id.candidate = 0;
                    rejects([&] { (void)tr::decode_receipt(tr::encode_receipt(receipt)); });
                } else {
                    for (auto name : tr::filenames)
                        write(dir / std::string(name), original);
                    std::filesystem::remove(path);
                    write(dir / "receipt.bin", bytes);
                    tr::inspect_export(dir, receipt);
                    if (group == "receipt") {
                        auto bad = bytes;
                        bad[25] ^= 1;
                        write(dir / "receipt.bin", bad);
                    } else
                        write(dir / "unexpected", "x");
                    rejects([&] { tr::inspect_export(dir, receipt); });
                }
            } else if (group == "checksum" || group == "truncated" || group == "trailing" ||
                       group == "concat" || group == "raw_bound" || group == "hash" ||
                       group == "permissions") {
                auto bad = original;
                if (group == "checksum")
                    bad[bad.size() - 8] ^= 1;
                if (group == "truncated")
                    bad.pop_back();
                if (group == "trailing")
                    bad += 'x';
                if (group == "concat")
                    bad += original;
                write(path, bad);
                info.compressed = bad.size();
                info.compressed_sha = provenance::sha256(bad);
                if (group == "raw_bound")
                    --info.raw;
                if (group == "hash")
                    info.raw_sha[0] ^= 1;
                if (group == "permissions")
                    CHECK(::chmod(path.c_str(), 0644) == 0);
                rejects([&] { tr::verify_stream(path, info); });
            } else
                CHECK(group == "roundtrip" || group == "chunks" || group == "empty" ||
                      group == "double_finish");
        }
        std::filesystem::remove_all(dir);
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
