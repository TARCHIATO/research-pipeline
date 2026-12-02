#include "research/source_report.hpp"
#include <fstream>
#include <iostream>
// Intentionally no fixture, DGP, seed or M1 owner reconstruction in this reader.
int main(int argc, char** argv) {
    try {
        using namespace research;
        if (argc < 4 || argc > 5)
            return 2;
        const std::string mode(argv[1]);
        if (mode == "recover" || mode == "repair") {
            auto run = DurableRecordedRuntime::open(
                argv[2], argv[3],
                mode == "repair" ? TailPolicy::truncate_incomplete : TailPolicy::reject);
            source_report(std::cout, run->input_sequence(), run->engine());
            return 0;
        }
        if (mode != "replay" && mode != "interrupt")
            return 2;
        const auto stop = mode == "interrupt" && argc == 5 ? std::stoull(argv[4]) : UINT64_MAX;
        auto source = SourceJournal::open(argv[2]);
        auto core = DurableSession::create(argv[3], source->config().account);
        RecordedRuntime runtime(source->config());
        const auto get = [&]() -> const SessionEngine& { return core->engine(); };
        const auto emit = [&](const Event& e) {
            if (core->engine().sequence() == stop)
                throw std::runtime_error("Injected interruption after committed account prefix");
            const auto out = core->append(e);
            if (!out.committed)
                throw std::runtime_error("Replay output not committed");
            return out.outcome;
        };
        std::uint64_t cursor{};
        while (true) {
            const auto input = source->read(cursor);
            if (!input)
                break;
            (void)runtime.apply(input.value, get, emit);
        }
        source_report(std::cout, source->sequence(), core->engine());
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
