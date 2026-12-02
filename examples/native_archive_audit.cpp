#include "../scenarios/family_output.hpp"
#include "research/build.hpp"
#include "research/native_archive.hpp"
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
             std::string_view(argv[5]) != "--replay-5" &&
             std::string_view(argv[5]) != "--retention"))
            return 2;
        const std::filesystem::path out = argv[1], frozen = argv[2], prior = argv[3],
                                    project = argv[4];
        if (provenance::hex(nd::file_hash(prior / "delivery_integrity.json")) !=
                "4a7f84f3328ad690bee57fd81228bb00fbd803d801ff44f9a4a818bf30f477ef" ||
            provenance::hex(nd::file_hash(prior / "source-manifest.sha256")) !=
                "63b1f7ecccd93bf5026eac7e21fd5358abd9f291c2a306da09bfe97806809550")
            throw std::runtime_error("sealed064 fixture binding");
        std::istringstream manifest(read(prior / "source-manifest.sha256"));
        std::string line;
        unsigned unchanged{};
        while (std::getline(manifest, line)) {
            const auto path = line.substr(66);
            if (path == "CMakeLists.txt" ||
                path == "research_pipeline/include/research/native_wal_result.hpp" ||
                path == "research_pipeline/src/native_wal_io.cpp" ||
                path == "research_pipeline/include/research/native_actor_journal.hpp" ||
                path == "research_pipeline/src/native_actor_journal.cpp" ||
                path == "research_pipeline/include/research/native_run.hpp" ||
                path == "research_pipeline/src/native_run.cpp" ||
                path == "research_pipeline/src/native_run_store.cpp")
                continue;
            if (provenance::hex(nd::file_hash(project / path)) != line.substr(0, 64))
                throw std::runtime_error("public064 input compatibility");
            ++unchanged;
        }
        const auto replace_image = [&](std::string flag) {
            std::array<char*, 7> args{argv[0], argv[1],     argv[2], argv[3],
                                      argv[4], flag.data(), nullptr};
            ::execve(argv[0], args.data(), environ);
            throw std::runtime_error("wal065 image replacement");
        };
        std::unique_ptr<nr::Session> session;
        if (argc == 6 && std::string_view(argv[5]) == "--retention") {
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const nr::Case id{nd::Cohort::validation, 0, 0, 13};
            const auto payload = session->committed_execution(id);
            const auto archived = nx::decode_archive_result(payload);
            const auto before = session->state();
            const auto owned = session->owned_bytes();
            const auto raw = session->actor_wal_path(id), stored = session->archived_wal_path(id);
            if (std::filesystem::exists(raw) ||
                owned + archived.durable.wal.bytes + 512 > 2147483648ULL ||
                std::filesystem::space(out).available < 3221225472ULL + archived.durable.wal.bytes)
                throw std::runtime_error("archive066 retention control preflight");
            session.reset();
            {
                nx::ArchiveReader reader(stored, archived.durable.wal, archived.archive);
                std::ofstream target(raw, std::ios::binary);
                std::array<std::byte, 16384> buffer{};
                std::uint64_t at{};
                while (at < reader.size()) {
                    auto n = static_cast<std::size_t>(
                        std::min<std::uint64_t>(buffer.size(), reader.size() - at));
                    reader.read(std::span(buffer).first(n), at);
                    target.write(reinterpret_cast<const char*>(buffer.data()),
                                 static_cast<std::streamsize>(n));
                    at += n;
                }
                reader.finish();
                target.close();
                if (::chmod(raw.c_str(), 0600) != 0)
                    throw std::runtime_error("archive066 control mode");
            }
            if (nd::file_hash(raw) != archived.durable.wal.hash)
                throw std::runtime_error("archive066 restored raw hash");
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const auto with_raw = session->owned_bytes();
            if (with_raw != owned + archived.durable.wal.bytes)
                throw std::runtime_error("archive066 duplicate accounting");
            const auto original = read(stored);
            auto corrupt = original;
            corrupt[60] ^= 1;
            {
                std::ofstream file(stored, std::ios::binary | std::ios::trunc);
                file << corrupt;
            }
            bool refused{};
            try {
                (void)session->reclaim_archived_wals();
            } catch (const std::exception&) {
                refused = true;
            }
            if (!refused || !std::filesystem::exists(raw) || session->state() != before)
                throw std::runtime_error("archive066 unsafe deletion");
            session.reset();
            {
                std::ofstream file(stored, std::ios::binary | std::ios::trunc);
                file << original;
            }
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const auto removed = session->reclaim_archived_wals();
            const auto second = session->reclaim_archived_wals();
            if (removed != archived.durable.wal.bytes || second ||
                session->owned_bytes() != owned || session->state() != before ||
                std::filesystem::exists(raw))
                throw std::runtime_error("archive066 reclaim mismatch");
            std::ofstream report(out / "retention.json");
            report << "{\"owned_before\":" << owned << ",\"owned_duplicate\":" << with_raw
                   << ",\"owned_after\":" << session->owned_bytes()
                   << ",\"removed_raw_bytes\":" << removed << ",\"second_reclaim_bytes\":" << second
                   << ",\"corrupt_archive_refused_before_delete\":true,\"sequence_before\":"
                   << before.sequence << ",\"sequence_after\":" << session->state().sequence
                   << ",\"key_reissue\":false}\n";
            report.close();
            session.reset();
            replace_image("--replay-13");
        }
        if (argc == 6 && std::string_view(argv[5]).starts_with("--replay-")) {
            const auto candidate = std::string_view(argv[5]) == "--replay-13"  ? 13U
                                   : std::string_view(argv[5]) == "--replay-2" ? 2U
                                                                               : 5U;
            session = nr::Session::open_fixture(out / "session", frozen,
                                                nd::file_hash(frozen / "design.txt"));
            const auto before = session->state();
            const auto owned = session->owned_bytes();
            const auto replay =
                nx::ArchiveExecutor::verify(*session, {nd::Cohort::validation, 0, 0, candidate});
            if (before != session->state() || owned != session->owned_bytes())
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
                   << ",\"read_only\":true,\"key_reissue\":false}\n";
            report.close();
            session.reset();
            std::cout << "065 closed WAL replay candidate " << candidate << " verified"
                      << std::endl;
            if (candidate == 13)
                replace_image("--replay-2");
            if (candidate == 2)
                replace_image("--replay-5");
            return 0;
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
            std::cout << "065 public training committed; starting fresh execution process"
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
            std::ofstream timeline(folder / "timeline.csv"), points(folder / "points.csv");
            fo::Trace trace{timeline, candidate, false, nullptr};
            const nr::Case id{nd::Cohort::validation, 0, 0, candidate};
            const auto epoch = nd::epoch(id.cohort, 0, 0).value;
            fo::Points point{points, {epoch.value + 65636000000ULL + 205}, false};
            CoverageTrace coverage{std::ofstream(folder / "coverage.bin", std::ios::binary), false};
            nx::Hooks hooks{&fo::Points::see,
                            &point,
                            &fo::Trace::observe,
                            &trace,
                            &CoverageTrace::observe,
                            &coverage,
                            [](void* p, const native_actor::Actor& actor) noexcept {
                                static_cast<fo::Trace*>(p)->owner = &actor;
                            },
                            &trace};
            const auto outcome = nx::ArchiveExecutor::run(*session, id, hooks);
            trace.owner = nullptr;
            if (trace.failed || point.failed || coverage.failed)
                throw std::runtime_error("execution065 audit writer");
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
            std::cout << "065 attested public candidate " << candidate << " complete" << std::endl;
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
                "\"campaign\":false,\"G2_closed\":false}\n";
        std::ofstream(out / "contract.txt") << nx::archive_contract;
        std::ofstream(out / "zlib_dependency.json")
            << "{\"compiled\":\"" << nx::archive_compiled_version() << "\",\"runtime\":\""
            << nx::archive_runtime_version() << "\"}\n";
        meta.close();
        session.reset();
        replace_image("--retention");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
