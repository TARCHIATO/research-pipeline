#include "research/economic_study.hpp"
#include <iostream>
#include <string>
int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string(argv[1]) == "prepare")
            research::economic::prepare(argv[2], std::stoull(argv[3]), argv[4]);
        else if (argc == 3 && std::string(argv[1]) == "freeze")
            research::economic::freeze(argv[2]);
        else if (argc == 3 && std::string(argv[1]) == "evaluate")
            research::economic::evaluate(argv[2]);
        else
            throw std::runtime_error("usage: economic_study prepare NEW_DIR POINTS PREVIOUS_SEEDS "
                                     "| freeze DIR | evaluate DIR");
        std::cout << "economic stage complete\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
