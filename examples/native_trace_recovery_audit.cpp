#include "research/build.hpp"
#include "research/native_trace.hpp"
#include <iostream>
#include <unistd.h>
using namespace research;
namespace nr = native_run;
namespace tr = native_trace;
struct Cut {
    unsigned phase{}, index{};
    static void hook(void* p, tr::TracePhase phase, std::uint32_t n) noexcept {
        const auto& cut = *static_cast<Cut*>(p);
        if (static_cast<unsigned>(phase) == cut.phase && (!cut.index || n == cut.index)) {
            ::dprintf(2, "cut phase=%u ordinal=%u\n", cut.phase, n);
            ::_exit(77);
        }
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 6)
            return 2;
        const std::string mode = argv[1];
        const std::filesystem::path root = argv[2], frozen = argv[3];
        Cut cut{static_cast<unsigned>(std::stoul(argv[4])),
                static_cast<unsigned>(std::stoul(argv[5]))};
        const tr::Diagnostics diag{&Cut::hook, &cut};
        const auto external = native_design::file_hash(frozen / "design.txt");
        const nr::Case id{native_design::Cohort::validation, 0, 0, 13};
        std::unique_ptr<nr::Session> s;
        tr::TraceRecovery report{};
        if (mode == "recover")
            s = nr::Session::recover_trace_exports_fixture(root, frozen, external, report, {},
                                                           diag);
        else
            s = nr::Session::open_fixture(root, frozen, external);
        if (mode == "export") {
            if (std::filesystem::exists(s->trace_export_path(id)))
                (void)s->erase_trace_export(id);
            (void)tr::Exporter::run(*s, id, diag);
        } else if (mode == "erase")
            (void)s->erase_trace_export(id, diag);
        else if (mode == "source_pending") {
            s->issue({native_design::Cohort::validation, 0, 1, 13});
            ::_exit(77);
        } else if (mode != "inspect" && mode != "recover")
            return 2;
        std::cout << "{\"sequence\":" << s->state().sequence
                  << ",\"pending\":" << s->state().pending
                  << ",\"owned_bytes\":" << s->owned_bytes()
                  << ",\"trace_bytes\":" << s->trace_bytes()
                  << ",\"removed_directories\":" << report.directories
                  << ",\"removed_files\":" << report.files << ",\"removed_bytes\":" << report.bytes
                  << ",\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
                  << build_contract_hash << "\",\"key_reissue\":false}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
