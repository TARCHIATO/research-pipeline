#include "research/target_reference.hpp"
#include <iostream>
int main(int argc, char** argv) {
    try {
        const std::string command = argc > 1 ? argv[1] : "";
        if (command == "create" && argc == 5)
            std::cout << research::target_reference::create(argv[2], argv[3], argv[4]) << '\n';
        else if (command == "verify" && argc == 4) {
            auto f = research::target_reference::load(argv[2], argv[3]);
            std::cout << "{\"payloads\":" << f.manifest().files.size() << ",\"math_contract\":\""
                      << research::target_reference::arithmetic_contract()
                      << "\",\"purpose\":\"offline_research_only\"}\n";
        } else if (command == "replay" && argc == 6) {
            auto f = research::target_reference::load(argv[2], argv[3]);
            const std::string set = argv[4];
            if (set != "validation" && set != "consumed")
                throw std::invalid_argument("cohort");
            research::target_reference::replay(
                f,
                set == "consumed" ? research::target_reference::Cohort::consumed_test
                                  : research::target_reference::Cohort::public_validation,
                argv[5]);
        } else
            throw std::invalid_argument(
                "target_reference create DELIVERY025 ARCHIVE025 NEW_BUNDLE | verify BUNDLE "
                "EXPECTED_SHA | replay BUNDLE EXPECTED_SHA validation|consumed NEW_OUTPUT");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
