#include "research/reference.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
int main(int argc, char** argv) {
    try {
        const std::string command = argc > 1 ? argv[1] : "";
        if (command == "create" && argc == 5) {
            auto hash = research::reference::create(argv[2], argv[3], argv[4]);
            std::cout << hash << '\n';
        } else if (command == "verify" && argc == 4) {
            auto f = research::reference::load(argv[2], argv[3]);
            std::cout << "{\"payloads\":" << f.manifest().files.size()
                      << ",\"points\":" << f.manifest().points
                      << ",\"purpose\":\"offline_research_only\"}\n";
        } else if (command == "replay" && argc == 6) {
            auto f = research::reference::load(argv[2], argv[3]);
            std::string cohort = argv[4];
            if (cohort != "validation" && cohort != "consumed")
                throw std::invalid_argument("cohort: validation or consumed");
            research::reference::replay(f,
                                        cohort == "consumed"
                                            ? research::reference::ReplaySet::consumed_test
                                            : research::reference::ReplaySet::public_validation,
                                        argv[5]);
            std::cout << "reference replay complete\n";
        } else
            throw std::invalid_argument("usage: reference_bundle create DELIVERY PRODUCER_ARCHIVE "
                                        "NEW_BUNDLE | verify BUNDLE EXPECTED_SHA256 | replay "
                                        "BUNDLE EXPECTED_SHA256 validation|consumed NEW_OUTPUT");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
