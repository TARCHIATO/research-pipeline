#include "../scenarios/evaluator_fixture.hpp"
#include "research/build.hpp"
#include "research/native_actor_journal.hpp"
#include <fstream>
#include <iostream>
using namespace research;
int main(int argc, char** argv) {
    try {
        if (argc != 2 || std::filesystem::exists(argv[1]))
            return 2;
        std::filesystem::path out = argv[1];
        std::filesystem::create_directories(out);
        std::ofstream contract(out / "contract.txt");
        contract << native_actor_journal::contract;
        contract.close();
        std::ofstream report(out / "cases.jsonl");
        for (unsigned which = 0; which < 3; ++which) {
            auto config = qualification::evaluated_config(which);
            qualification::CloseoutQuotes source(qualification::evaluated_case(which));
            native_evaluator::Runner baseline(config);
            auto path = out / ("case_" + std::to_string(which) + ".wal");
            auto durable = native_actor_journal::Durable::create(path, config);
            std::array<native_scenario::Quote, native_actor_journal::batch_capacity> batch{};
            std::size_t size{};
            unsigned reopens{};
            for (std::uint32_t n = 0; n < native_scenario::total; ++n) {
                auto q = source.next();
                if (baseline.step(q) != Status::ok)
                    throw std::runtime_error("baseline step");
                batch[size++] = q;
                const bool boundary = n + 1 == native_scenario::warmup + 1 ||
                                      n + 1 == native_scenario::warmup + 1001 ||
                                      n + 1 == native_scenario::warmup + native_scenario::score + 1;
                if (size == batch.size() || boundary || n + 1 == native_scenario::total) {
                    durable->append(std::span(batch).first(size));
                    size = 0;
                    if (boundary) {
                        auto before = durable->view();
                        durable.reset();
                        durable = native_actor_journal::Durable::open(path, config);
                        if (durable->view().digest != before.digest ||
                            durable->view().funding != before.funding ||
                            durable->view().pending_buy != before.pending_buy ||
                            durable->view().pending_sell != before.pending_sell)
                            throw std::runtime_error("boundary mismatch");
                        ++reopens;
                    }
                }
            }
            auto expected = baseline.finish();
            auto actual = durable->finish();
            auto a = native_actor_journal::final_digest(baseline.actor().view(), expected);
            auto b = native_actor_journal::final_digest(durable->view(), actual);
            if (a != b)
                throw std::runtime_error("final replay mismatch");
            auto commands = durable->commands();
            auto token = durable->last_output();
            durable.reset();
            durable = native_actor_journal::Durable::open(path, config);
            if (native_actor_journal::final_digest(durable->view(), durable->finish()) != b ||
                durable->commands() != commands)
                throw std::runtime_error("finished reopen mismatch");
            report << "{\"case\":" << which << ",\"quotes\":" << durable->view().quotes
                   << ",\"commands\":" << commands << ",\"reopens\":" << reopens + 1
                   << ",\"final_digest\":\"" << provenance::hex(b) << "\",\"last_output\":\""
                   << provenance::hex(token) << "\",\"pnl\":" << actual.pnl.value
                   << ",\"max_drawdown\":" << actual.max_drawdown.value
                   << ",\"position\":" << actual.position.value
                   << ",\"cash_postings\":" << durable->view().cash_postings
                   << ",\"return_defined\":" << actual.return_defined
                   << ",\"censored\":" << actual.censored << "}\n";
        }
        std::ofstream metadata(out / "metadata.json");
        metadata << "{\"source_hash\":\"" << source_hash << "\",\"contract_sha256\":\""
                 << provenance::hex(provenance::sha256(native_actor_journal::contract))
                 << "\",\"public_conformance_only\":true,\"external_transport\":false,\"campaign\":"
                    "false,\"G2_closed\":false}\n";
        std::cout << "three public cases journaled and replayed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
