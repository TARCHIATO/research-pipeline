#include "research/forecast_study.hpp"
#include <iostream>
#include <string>
int main(int argc, char** argv) {
    try {
        if (argc != 3 && argc != 4)
            throw std::runtime_error("Usage: forecast_study prepare|freeze|evaluate "
                                     "STUDY_DIRECTORY [POINTS_FOR_PREPARE]");
        const std::string action = argv[1];
        if (action == "prepare") {
            std::size_t points = 4096;
            if (argc == 4) {
                const std::string text = argv[3];
                std::size_t consumed{};
                points = static_cast<std::size_t>(std::stoull(text, &consumed));
                if (consumed != text.size())
                    throw std::runtime_error("invalid points");
            }
            research::study::prepare(argv[2], points);
        } else if (action == "freeze" && argc == 3)
            research::study::freeze(argv[2]);
        else if (action == "evaluate" && argc == 3)
            research::study::evaluate(argv[2]);
        else
            throw std::runtime_error("unknown stage/arguments");
        std::cout << action << " committed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
