#include "research/ablation.hpp"
#include <iostream>
int main(int argc, char** argv) {
    try {
        if (argc != 4)
            throw std::runtime_error("prepare|validate|evaluate NEW_DIR POINTS");
        const auto n = std::stoull(argv[3]);
        const std::string stage = argv[1];
        if (stage == "prepare")
            research::ablation::prepare(argv[2], n);
        else if (stage == "validate")
            research::ablation::validate(argv[2], n);
        else if (stage == "evaluate")
            research::ablation::evaluate(argv[2], n);
        else
            throw std::runtime_error("stage");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
