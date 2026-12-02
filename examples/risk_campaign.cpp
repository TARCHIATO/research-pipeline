#include "research/risk_campaign.hpp"
#include "research/build.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sys/random.h>
#include <unistd.h>
namespace rc = research::risk_campaign;
int main(int argc, char** argv) {
    try {
        const auto executable = std::filesystem::canonical(argv[0]);
        const rc::Identity identity{research::source_hash, research::build_contract_hash,
                                    rc::file_sha256(executable)};
        if (argc == 3 && std::string_view(argv[1]) == "prepare") {
            rc::Seeds seeds{};
            for (std::size_t i = 0; i < seeds.size(); ++i) {
                do {
                    if (::getentropy(&seeds[i], sizeof(seeds[i])) != 0)
                        throw std::runtime_error("OS entropy");
                } while (!seeds[i] ||
                         std::find(seeds.begin(), seeds.begin() + static_cast<std::ptrdiff_t>(i),
                                   seeds[i]) != seeds.begin() + static_cast<std::ptrdiff_t>(i));
            }
            rc::prepare(argv[2], seeds, rc::Role::reserved_synthetic);
        } else if (argc == 3 && std::string_view(argv[1]) == "public") {
            rc::Seeds seeds{};
            for (std::size_t i = 0; i < seeds.size(); ++i)
                seeds[i] = 300001 + 73 * i;
            rc::prepare(argv[2], seeds, rc::Role::public_fixture);
        } else if (argc == 3 && std::string_view(argv[1]) == "freeze") {
            std::ifstream f(executable.parent_path() / "source-manifest.sha256", std::ios::binary);
            if (!f)
                throw std::runtime_error("source inventory");
            const std::string inventory{std::istreambuf_iterator<char>(f),
                                        std::istreambuf_iterator<char>()};
            std::cout << rc::freeze(argv[2], identity, inventory) << '\n';
            return 0;
        } else if (argc == 4 && std::string_view(argv[1]) == "evaluate")
            rc::evaluate(argv[2], argv[3], identity);
        else if (argc == 5 && std::string_view(argv[1]) == "replay")
            rc::replay(argv[2], argv[3], identity, argv[4]);
        else
            throw std::runtime_error(
                "usage: risk_campaign prepare|public|freeze DIRECTORY | evaluate DIRECTORY "
                "EXPECTED_SHA256 | replay DIRECTORY EXPECTED_SHA256 NEW_OUTPUT");
        std::cout << "campaign stage complete\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
