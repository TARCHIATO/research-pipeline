#include "research/build.hpp"
#include "research/native_campaign.hpp"
#include <fstream>
#include <iostream>
using namespace research;
namespace nc = native_campaign;
namespace ns = native_scenario;
namespace nd = native_design;
int main(int argc, char** argv) {
    try {
        if (argc != 4 || std::filesystem::exists(argv[1]))
            return 2;
        const std::filesystem::path out = argv[1], frozen = argv[3];
        const auto f = static_cast<unsigned>(std::stoul(argv[2]));
        if (f >= 8)
            return 2;
        const auto external = nd::file_hash(frozen / "design.txt");
        std::filesystem::create_directory(out);
        auto ledger = nc::Ledger::create_fixture(out / "ledger", frozen, external);
        const nc::Case c{nd::Cohort::reserved, f, 0, 1};
        auto t = ledger->issue(c);
        const auto key_commit = t.key_commitment();
        nc::Generator generator(std::move(t));
        ns::PublicId public_id{static_cast<ns::Family>(f), 0, {1000000000}};
        ns::Generator legacy(public_id);
        auto conformance = nc::Generator::public_conformance(public_id);
        std::ofstream market(out / "market.bin", std::ios::binary);
        market.exceptions(std::ios::failbit | std::ios::badbit);
        provenance::Sha256 public_hash, adapted_hash;
        for (unsigned i = 0; i < ns::total; ++i) {
            const auto q = generator.next(), a = legacy.next(), b = conformance.next();
            if (!q || !a || !b || a.value != b.value ||
                legacy.evaluator_truth() != conformance.evaluator_truth())
                throw std::runtime_error("061 generator conformance");
            auto encoded = ns::encode(q.value), old = ns::encode(a.value),
                 new_public = ns::encode(b.value);
            if (!encoded || !old || !new_public)
                throw std::runtime_error("061 quote codec");
            market.write(reinterpret_cast<const char*>(encoded.value.bytes.data()),
                         static_cast<std::streamsize>(encoded.value.size));
            if (public_hash.update({reinterpret_cast<const std::uint8_t*>(old.value.bytes.data()),
                                    old.value.size}) != Status::ok ||
                adapted_hash.update(
                    {reinterpret_cast<const std::uint8_t*>(new_public.value.bytes.data()),
                     new_public.value.size}) != Status::ok)
                throw std::runtime_error("061 hash");
        }
        market.close();
        if (generator.next() || conformance.next())
            throw std::runtime_error("061 terminal");
        const auto result = nd::file_hash(out / "market.bin");
        ledger->complete(c, result);
        auto paired = c;
        paired.candidate = 2;
        auto pair = ledger->issue(paired);
        if (pair.key_commitment() != key_commit)
            throw std::runtime_error("061 common key");
        ledger->complete(
            paired,
            provenance::sha256("public paired-key control only, not second evaluated trajectory"));
        auto state = ledger->state();
        ledger.reset();
        ledger = nc::Ledger::open_fixture(out / "ledger", frozen, external);
        if (ledger->state() != state)
            throw std::runtime_error("061 reopen");
        std::ofstream meta(out / "case.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
             << build_contract_hash << "\",\"external\":\"" << provenance::hex(external)
             << "\",\"family\":" << f << ",\"ordinal\":0,\"cohort\":2,\"candidate\":1,\"epoch\":"
             << nd::epoch(nd::Cohort::reserved, f, 0).value.value << ",\"key_commitment\":\""
             << provenance::hex(key_commit) << "\",\"market_sha256\":\"" << provenance::hex(result)
             << "\",\"public050_sha256\":\"" << provenance::hex(public_hash.finish())
             << "\",\"adapted050_sha256\":\"" << provenance::hex(adapted_hash.finish())
             << "\",\"quotes\":" << ns::total << ",\"ledger_records\":" << state.sequence
             << ",\"public_fixture\":true,\"reserved_activation\":false,\"fit\":false,\"economic_"
                "campaign\":false,\"paired_control_not_second_trajectory\":true}\n";
        std::ofstream(out / "contract.txt") << nc::contract;
        std::cout << "061 public generator and durable ticket conformance family " << f << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
