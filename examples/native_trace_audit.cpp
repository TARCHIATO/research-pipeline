#include "../scenarios/family_output.hpp"
#include "research/build.hpp"
#include "research/native_trace.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
extern char** environ;
using namespace research;
namespace nx = native_execution;
namespace nt = native_training;
namespace nd = native_design;
namespace nr = native_run;
namespace fo = qualification::family_output;
std::string read(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    f.exceptions(std::ios::badbit);
    if (!f)
        throw std::runtime_error("public fixture missing");
    return {std::istreambuf_iterator<char>(f), {}};
}
struct CoverageTrace {
    std::ofstream stream;
    bool failed{};
    static void observe(void* p, const nx::Coverage& c) noexcept {
        auto& s = *static_cast<CoverageTrace*>(p);
        try {
            const auto b = nx::encode_coverage(c);
            s.stream.write(reinterpret_cast<const char*>(b.data()), b.size());
            s.failed = s.failed || !s.stream.good();
        } catch (...) {
            s.failed = true;
        }
    }
};
int main(int argc, char** argv) {
    try {
        if ((argc != 5 && argc != 6) || (argc == 5 && std::filesystem::exists(argv[1])) ||
            (argc == 6 && std::string_view(argv[5]) != "--execute" &&
             std::string_view(argv[5]) != "--replay-13" &&
             std::string_view(argv[5]) != "--replay-2" &&
             std::string_view(argv[5]) != "--replay-5" && std::string_view(argv[5]) != "--evict" &&
             std::string_view(argv[5]) != "--regenerate"))
            return 2;
        const std::filesystem::path out = argv[1], frozen = argv[2], prior = argv[3],
                                    project = argv[4];
        if (provenance::hex(nd::file_hash(prior / "delivery_integrity.json")) !=
                "cd4f334cafadbe877c3e0c4a5f0ea81362d75ffed2c75fe4191484e5cae312a5" ||
            provenance::hex(nd::file_hash(prior / "source-manifest.sha256")) !=
                "13ca55b9e364d44d5bcf03848c57aa8ef3e65ec9399185894cc8615527728f74")
            throw std::runtime_error("sealed067 fixture binding");
        std::istringstream manifest(read(prior / "source-manifest.sha256"));
        std::string line;
        unsigned unchanged{};
        while (std::getline(manifest, line)) {
            const auto path = line.substr(66);
            if (path == "CMakeLists.txt" ||
                path == "research_pipeline/include/research/native_trace.hpp" ||
                path == "research_pipeline/src/native_trace.cpp" ||
                path == "research_pipeline/apps/native_trace_audit.cpp" ||
                path == "research_pipeline/include/research/native_run.hpp" ||
                path == "research_pipeline/src/native_run_store.cpp")
                continue;
            if (provenance::hex(nd::file_hash(project / path)) != line.substr(0, 64))
                throw std::runtime_error("public067 input compatibility");
            ++unchanged;
        }
        const auto replace_image = [&](std::string flag) {
            std::array<char*, 7> args{argv[0], argv[1],     argv[2], argv[3],
                                      argv[4], flag.data(), nullptr};
            ::execve(argv[0], args.data(), environ);
            throw std::runtime_error("wal065 image replacement");
        };
        std::unique_ptr<nr::Session> session;
        if (argc == 6 && (std::string_view(argv[5]) == "--evict" ||
                          std::string_view(argv[5]) == "--regenerate")) {
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const nr::Case id{nd::Cohort::validation, 0, 0, 13};
            const auto before = session->state();
            const auto bytes = session->owned_bytes();
            const auto hash = nd::file_hash(session->archived_wal_path(id));
            if (std::string_view(argv[5]) == "--evict") {
                const auto receipt = session->inspect_trace(id);
                std::ofstream(out / "trace13_before.bin", std::ios::binary)
                    << native_trace::encode_receipt(receipt);
                // Refuse deletion if the immutable primary evidence no longer verifies.
                const auto archive_path = session->archived_wal_path(id);
                const auto original = read(archive_path);
                auto corrupt = original;
                corrupt[60] ^= 1;
                {
                    std::ofstream f(archive_path, std::ios::binary | std::ios::trunc);
                    f << corrupt;
                }
                bool refused{};
                try {
                    (void)session->erase_trace_export(id);
                } catch (const std::exception&) {
                    refused = true;
                }
                {
                    std::ofstream f(archive_path, std::ios::binary | std::ios::trunc);
                    f << original;
                }
                if (!refused || !std::filesystem::exists(session->trace_export_path(id)))
                    throw std::runtime_error("trace067 unsafe erase");
                const auto removed = session->erase_trace_export(id);
                if (session->owned_bytes() + removed != bytes || before != session->state() ||
                    removed != native_trace::physical_bytes(receipt) ||
                    hash != nd::file_hash(session->archived_wal_path(id)))
                    throw std::runtime_error("trace067 erase accounting");
                std::ofstream(out / "eviction.json")
                    << "{\"removed\":" << removed << ",\"owned_before\":" << bytes
                    << ",\"owned_after\":" << session->owned_bytes()
                    << ",\"corrupt_primary_refused\":true,\"key_reissue\":false}\n";
                session.reset();
                replace_image("--regenerate");
            }
            const auto receipt = native_trace::Exporter::run(*session, id);
            if (native_trace::encode_receipt(receipt) != read(out / "trace13_before.bin") ||
                session->state() != before ||
                hash != nd::file_hash(session->archived_wal_path(id)) ||
                session->owned_bytes() != bytes + native_trace::physical_bytes(receipt))
                throw std::runtime_error("trace067 regeneration changed evidence");
            std::ofstream(out / "regeneration.json")
                << "{\"identical_receipt\":true,\"owned_bytes\":" << session->owned_bytes()
                << ",\"sequence\":" << before.sequence << ",\"key_reissue\":false}\n";
            session.reset();
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            return 0;
        }
        if (argc == 6 && std::string_view(argv[5]).starts_with("--replay-")) {
            const auto candidate = std::string_view(argv[5]) == "--replay-13"  ? 13U
                                   : std::string_view(argv[5]) == "--replay-2" ? 2U
                                                                               : 5U;
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const auto before = session->state();
            const auto owned = session->owned_bytes();
            const nr::Case id{nd::Cohort::validation, 0, 0, candidate};
            const auto payload = session->committed_execution(id);
            const auto archive = nx::decode_archive_result(payload);
            const auto walhash = nd::file_hash(session->archived_wal_path(id));
            const auto trace = native_trace::Exporter::run(*session, id);
            const nx::Replay replay{archive.durable.wal.hash, archive.durable.result.proof.final,
                                    archive.durable.wal.bytes, archive.durable.wal.commands,
                                    archive.durable.result.proof.quotes};
            if (before != session->state() ||
                owned + native_trace::physical_bytes(trace) != session->owned_bytes() ||
                walhash != nd::file_hash(session->archived_wal_path(id)))
                throw std::runtime_error("wal065 replay mutated session");
            std::ofstream report(out / ("replay-" + std::to_string(candidate) + ".json"));
            report << "{\"candidate\":" << candidate << ",\"bytes\":" << replay.bytes
                   << ",\"commands\":" << replay.commands << ",\"quotes\":" << replay.quotes
                   << ",\"wal_sha256\":\"" << provenance::hex(replay.wal)
                   << "\",\"final_sha256\":\"" << provenance::hex(replay.final)
                   << "\",\"session_sequence_before\":" << before.sequence
                   << ",\"session_sequence_after\":" << session->state().sequence
                   << ",\"owned_bytes_before\":" << owned
                   << ",\"owned_bytes_after\":" << session->owned_bytes()
                   << ",\"primary_read_only\":true,\"owned_export\":true,\"key_reissue\":false}\n";
            report.close();
            session.reset();
            std::cout << "068 closed WAL replay candidate " << candidate << " verified"
                      << std::endl;
            if (candidate == 13)
                replace_image("--replay-2");
            if (candidate == 2)
                replace_image("--replay-5");
            replace_image("--evict");
        }
        if (argc == 5) {
            std::filesystem::create_directory(out);
            session = nr::Session::create_fixture(out / "session", frozen,
                                                  nd::file_hash(frozen / "design.txt"));
            session->begin_train();
            static constexpr std::array<std::string_view, 12> cases{
                "a65e8f391cffbd483eb86eaec3709725e9d9109a0ae39d6b4f680dc84f85a87d",
                "4f8ba6c569c4eadd401d278c702881ca6015779bb33f5a704207955a9fb792f3",
                "aec5d846bafa50a0b0395a073950536064a9ca00a447e063d0d988441d871467",
                "d9307fa3d728b1d9e25fbc13ba8fcd61c92cdfafa27971846ee3254a1718cde3",
                "5634b9f6c9f8fac921067ca2d545dc8044ddc520119b6094d9de4ba80dddead9",
                "91d11e7764087a7324de239a1020db59711217c8c53a42e14a32d46fdf3094ae",
                "e78361fa8f66ae9233927389d06b0614c5cc68122a3348a52a1e28da8c7a2ec7",
                "055fea1d7fa7e67c0917047c7b767182c653f89b601f7c9e73fbfa670d58be15",
                "2475a8e3c4bcc5d1920635003e1cb389c1d2080c1782b19fb0921306d3433936",
                "731b6f48ce338d9fd0e8f379c057c59f148da4b561dfe6c3cdc70ea7f347c124",
                "40725b32e13c3c555e13cb79d5a2914ae86305517b0f9bdd423aa8e69e3c1db6",
                "2e43c4d91488b75bde365d5cbd778b06223ab44027512e0083abbe8277cb74d9"};
            for (unsigned i = 0; i < 12; ++i) {
                const auto bytes =
                    read(project / "runs/increment_063_final/public-release/session/artifacts" /
                         std::string(cases[i]));
                if (provenance::hex(provenance::sha256(bytes)) != cases[i])
                    throw std::runtime_error("sealed063 case hash");
                const auto info = nt::decode_case(bytes).info;
                const nr::Case c{nd::Cohort::train, i / 4, i % 4, 0};
                if (info.id != c)
                    throw std::runtime_error("public063 case order");
                session->issue(c);
                for (unsigned n = 0; n < native_scenario::total; ++n)
                    if (!session->next())
                        throw std::runtime_error("public063 source early");
                if (session->next() || session->source_commitment() != info.quote_hash)
                    throw std::runtime_error("public063 replay source mismatch");
                session->complete_train(c, bytes);
            }
            auto trainer = std::make_unique<nt::Trainer>(*session);
            trainer->seal();
            std::filesystem::create_directory(out / "models");
            for (unsigned slot = 0; slot < 3; ++slot) {
                const auto fitted = trainer->fit(slot);
                std::ofstream(out / "models" / (std::to_string(slot) + ".model"))
                    << fitted.view().model;
            }
            trainer.reset();
            session->begin_validation_verified();
            session.reset();
            // A new process releases fit workspaces and allocator/sanitizer history.
            // Keep the exact512MiB peak-RSS contract for the execution phase.
            std::cout << "068 public training committed; starting fresh execution process"
                      << std::endl;
            std::array<char*, 7> arguments{argv[0], argv[1], argv[2],
                                           argv[3], argv[4], const_cast<char*>("--execute"),
                                           nullptr};
            // exec replaces this process image; no waiting fit process retains its heap.
            ::execve(argv[0], arguments.data(), environ);
            throw std::runtime_error("execution065 worker exec");
        }
        session = nr::Session::open_fixture(out / "session", frozen,
                                            nd::file_hash(frozen / "design.txt"));
        std::ofstream results(out / "results.csv");
        results << "candidate,return_defined,censored,hard_fault,return,mdd,exposure,covered_ns,"
                   "risk_breach_ns,quotes,final_hash,result_hash\n";
        results.precision(17);
        for (auto candidate : {13U, 2U, 5U}) {
            const auto folder = out / ("candidate-" + std::to_string(candidate));
            std::filesystem::create_directory(folder);
            const nr::Case id{nd::Cohort::validation, 0, 0, candidate};
            const auto outcome = native_trace::ManagedExecutor::run(*session, id);
            if (session->trace_bytes() != 0 || !std::filesystem::is_empty(out / "session/traces"))
                throw std::runtime_error("trace067 live output leak");
            const auto archived = outcome.view();
            const auto& durable = archived.durable;
            const auto& v = durable.result;
            const auto metric = nx::metric(v);
            std::ofstream(folder / "result.bin", std::ios::binary) << durable.inner;
            std::ofstream(folder / "durable_result.bin", std::ios::binary) << archived.inner;
            std::ofstream(folder / "archive_result.bin", std::ios::binary) << outcome.bytes();
            std::ofstream(folder / "source.bin", std::ios::binary) << v.source_config;
            std::ofstream(folder / "financing.bin", std::ios::binary) << v.finance_config;
            std::ofstream(folder / "evaluation.bin", std::ios::binary) << v.eval_config;
            std::ofstream(folder / "economy.bin", std::ios::binary) << v.economy;
            std::ofstream summary(folder / "summary.json");
            fo::report(summary, v.summary);
            results << candidate << ',' << metric.return_defined << ',' << metric.censored << ','
                    << metric.hard_fault << ',' << metric.simple_return << ',' << metric.mdd << ','
                    << metric.exposure << ',' << metric.covered_ns << ',' << metric.risk_breach_ns
                    << ',' << v.proof.quotes << ',' << provenance::hex(v.proof.final) << ','
                    << provenance::hex(provenance::sha256(durable.inner)) << '\n';
            std::cout << "068 attested public candidate " << candidate << " complete" << std::endl;
        }
        results.close();
        const auto state = session->state();
        const auto owned = session->owned_bytes();
        session.reset();
        session = nr::Session::open_fixture(out / "session", frozen,
                                            nd::file_hash(frozen / "design.txt"));
        if (session->state() != state)
            throw std::runtime_error("execution065 result recovery");
        std::ofstream meta(out / "metadata.json");
        meta << "{\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
             << build_contract_hash << "\",\"external\":\""
             << provenance::hex(session->commitment())
             << "\",\"public_fixture\":true,\"training_cases_replayed\":12,\"training_quotes\":"
                "967632,\"training_rows\":106800,\"actual_fits\":3,\"training_execution_processes_"
                "separated\":true,\"attested_cases\":3,"
                "\"execution_quotes\":241908,\"session_records\":"
             << state.sequence << ",\"owned_bytes\":" << owned
             << ",\"unchanged_prior_source_files\":" << unchanged
             << ",\"selection\":false,\"reserved_activation\":false,\"bootstrap\":false,"
                "\"live_csv_bytes\":0,\"campaign\":false,\"G2_closed\":false}\n";
        std::ofstream(out / "contract.txt") << native_trace::contract;
        std::ofstream(out / "recovery_contract.txt") << native_trace::recovery_contract;
        std::ofstream(out / "zlib_dependency.json")
            << "{\"compiled\":\"" << nx::archive_compiled_version() << "\",\"runtime\":\""
            << nx::archive_runtime_version() << "\"}\n";
        meta.close();
        session.reset();
        replace_image("--replay-13");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
