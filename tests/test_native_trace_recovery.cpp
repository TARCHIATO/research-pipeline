#include "research/native_trace_recovery.hpp"
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace research;
namespace tr = native_trace;
namespace rec = tr::recovery_detail;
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
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << s;
    f.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
void sparse(const std::filesystem::path& p, std::uint64_t n) {
    std::ofstream f(p, std::ios::binary);
    f.seekp(static_cast<std::streamoff>(n - 1));
    f.put('x');
    f.close();
    CHECK(::chmod(p.c_str(), 0600) == 0);
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 3);
        const std::string group = argv[1];
        const auto root =
            std::filesystem::path(argv[2]) / (group + "_" + std::to_string(::getpid()));
        const auto dir = root / "1-0-0-13.wal.pending";
        std::filesystem::create_directories(dir);
        CHECK(::chmod(dir.c_str(), 0700) == 0);
        if (group == "canonical" || group == "name" || group == "cohort") {
            if (group == "canonical")
                CHECK(rec::pending_case("1-0-0-13.wal.pending") ==
                      native_campaign::Case{native_design::Cohort::validation, 0, 0, 13});
            if (group == "name")
                for (auto name :
                     {"01-0-0-13.wal.pending", "1-0-0-0.wal.pending", "1-0-0-13.wal.trace",
                      "1-0-0-13-4.wal.pending", "1-0-0-4294967296.wal.pending"})
                    rejects([&] { (void)rec::pending_case(name); });
            if (group == "cohort")
                for (auto name : {"0-0-0-0.wal.pending", "3-0-0-13.wal.pending"})
                    rejects([&] { (void)rec::pending_case(name); });
        } else if (group == "empty" || group == "partial_receipt") {
            if (group == "partial_receipt")
                write(dir / "receipt.bin", "RPTC067\n");
            const auto p = rec::inspect_pending(dir);
            CHECK(p.bytes == (group == "empty" ? 0 : 8) && p.count == (group == "empty" ? 0 : 1));
        } else if (group == "unknown" || group == "nested" || group == "file_bound" ||
                   group == "aggregate" || group == "receipt_size" || group == "directory_mode") {
            if (group == "unknown")
                write(dir / "not_owned", "x");
            if (group == "nested")
                std::filesystem::create_directory(dir / "points.csv.gz");
            if (group == "file_bound")
                sparse(dir / "points.csv.gz", tr::export_max_bytes + 1);
            if (group == "aggregate") {
                sparse(dir / "points.csv.gz", 5000000);
                sparse(dir / "coverage.bin.gz", 5000000);
            }
            if (group == "receipt_size")
                sparse(dir / "receipt.bin", tr::receipt_bytes + 1);
            if (group == "directory_mode")
                CHECK(::chmod(dir.c_str(), 0755) == 0);
            rejects([&] { (void)rec::inspect_pending(dir); });
        } else {
            tr::WriteBudget budget;
            tr::StreamInfo info;
            {
                tr::GzipBuffer b(dir / "points.csv.gz", budget);
                std::ostream out(&b);
                out << "valid bounded scientific trace\n";
                info = b.finish();
            }
            const auto bytes = read(dir / "points.csv.gz");
            tr::verify_stream(dir / "points.csv.gz", info);
            if (group == "symlink" || group == "hardlink" || group == "permissions" ||
                group == "root_symlink") {
                if (group == "permissions")
                    CHECK(::chmod((dir / "points.csv.gz").c_str(), 0644) == 0);
                if (group == "symlink")
                    std::filesystem::create_symlink(dir / "points.csv.gz", dir / "timeline.csv.gz");
                if (group == "hardlink")
                    std::filesystem::create_hard_link(dir / "points.csv.gz",
                                                      dir / "timeline.csv.gz");
                auto path = dir;
                if (group == "root_symlink") {
                    std::filesystem::create_directory(root / "other");
                    path = root / "other/1-0-0-13.wal.pending";
                    std::filesystem::create_directory_symlink(dir, path);
                }
                rejects([&] { (void)rec::inspect_pending(path); });
                CHECK(read(dir / "points.csv.gz") == bytes);
            } else {
                tr::Receipt receipt{};
                receipt.id = {native_design::Cohort::validation, 0, 0, 13};
                receipt.case_result = provenance::sha256("case");
                receipt.source = provenance::sha256("source");
                receipt.build = provenance::sha256("build");
                receipt.format = provenance::sha256(tr::format_contract);
                receipt.streams = {info, info, info};
                for (auto name : tr::filenames)
                    if (name != "points.csv.gz")
                        write(dir / std::string(name), bytes);
                auto encoded = tr::encode_receipt(receipt);
                if (group == "receipt_malformed")
                    encoded.back() ^= 1;
                if (group == "receipt_identity") {
                    receipt.id.candidate = 2;
                    encoded = tr::encode_receipt(receipt);
                }
                if (group == "stream_mismatch")
                    write(dir / "timeline.csv.gz", "truncated");
                write(dir / "receipt.bin", encoded);
                if (group == "receipt_malformed" || group == "receipt_identity" ||
                    group == "stream_mismatch")
                    rejects([&] { (void)rec::inspect_pending(dir); });
                else {
                    if (group == "missing_files")
                        std::filesystem::remove(dir / "coverage.bin.gz");
                    const auto before = read(dir / "receipt.bin");
                    const auto plan = rec::inspect_pending(dir);
                    CHECK(plan.id == receipt.id && plan.receipt == before &&
                          plan.count == (group == "missing_files" ? 3 : 4));
                    CHECK(read(dir / "receipt.bin") == before);
                    CHECK(group == "readonly" || group == "missing_files");
                }
            }
        }
        std::filesystem::remove_all(root);
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
