#include "research/source_report.hpp"
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 4)
            return 2;
        auto r = research::DurableRecordedRuntime::open(argv[1], argv[2]);
        const auto live = r->admission(r->engine().now());
        if (!live.requires_boot || live.intent.may_increase || live.intent.may_reduce)
            throw std::runtime_error("Recovery must require a new boot");
        const auto inputs = r->input_sequence(), events = r->engine().sequence(),
                   digest = r->engine().digest();
        bool refused{};
        try {
            research::SourceInput timer{};
            timer.available = r->engine().now();
            (void)r->append(timer);
        } catch (const research::JournalError& e) {
            refused = e.failure() == research::JournalFailure::incompatible;
        }
        if (!refused || r->input_sequence() != inputs || r->engine().sequence() != events ||
            r->engine().digest() != digest)
            throw std::runtime_error("Fresh boot gate failed");
        if (argc == 4) {
            std::ofstream out(argv[3]);
            out << "{\"requires_boot\":true,\"intent_increase\":false,\"intent_reduce\":false,"
                   "\"append_without_boot_refused\":true,\"inputs\":"
                << inputs << ",\"events\":" << events << ",\"digest\":" << digest << "}\n";
        }
        research::g1_report(std::cout, *r);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
