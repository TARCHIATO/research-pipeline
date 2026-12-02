#include "research/source_report.hpp"
#include <iostream>
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        const auto runtime = research::DurableRecordedRuntime::open(argv[1], argv[2]);
        research::service_report(std::cout, runtime->input_sequence(), runtime->engine(),
                                 runtime->service());
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
