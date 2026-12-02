#include "research/build.hpp"
#include "research/native_scenario.hpp"
#include <fstream>
#include <iostream>
namespace ns = research::native_scenario;
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::filesystem::path dir = argv[1];
        if (!std::filesystem::create_directory(dir))
            throw std::runtime_error("new public output directory required");
        std::ofstream catalog(dir / "cases.csv");
        catalog.exceptions(std::ios::failbit | std::ios::badbit);
        catalog << "family,ordinal,public_key,quotes,quote_sha256,score_moves,gaps,reflections,"
                   "native_input_sha256\n";
        std::ofstream warm(dir / "warmup.bin", std::ios::binary);
        warm.exceptions(std::ios::failbit | std::ios::badbit);
        for (unsigned f = 0; f < 8; ++f) {
            ns::PublicId id{static_cast<ns::Family>(f), 0, {1000000000}};
            ns::Generator g(id);
            research::provenance::Sha256 hash, native_hash;
            auto emitter = std::make_unique<ns::Emitter>(id);
            auto absorb = [&](research::SourceInput input, std::uint64_t sequence) {
                input.sequence = sequence;
                const auto b = research::encode_source_input(input);
                if (!b ||
                    native_hash.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                                        b.value.size}) != research::Status::ok)
                    throw std::runtime_error("native source canonical digest");
            };
            absorb(emitter->snapshot(), 1);
            std::ofstream quotes(dir / ("case-" + std::to_string(f) + ".bin"), std::ios::binary),
                truth(dir / ("truth-evaluator-only-" + std::to_string(f) + ".csv"));
            quotes.exceptions(std::ios::failbit | std::ios::badbit);
            truth.exceptions(std::ios::failbit | std::ios::badbit);
            truth
                << "score_tick,previous_latent,latent,bias,move_rate,delta,gap,reflected,stress\n";
            unsigned moves{}, gaps{}, reflections{};
            for (unsigned n = 0; n < ns::total; ++n) {
                const auto q = g.next();
                if (!q)
                    throw std::runtime_error("public generator");
                absorb(emitter->append(q.value), static_cast<std::uint64_t>(n) + 2);
                const auto b = ns::encode(q.value);
                if (!b || hash.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                                       b.value.size}) != research::Status::ok)
                    throw std::runtime_error("public quote codec/digest");
                if (n < ns::warmup) {
                    if (f == 0)
                        warm.write(reinterpret_cast<const char*>(b.value.bytes.data()),
                                   static_cast<std::streamsize>(b.value.size));
                } else {
                    quotes.write(reinterpret_cast<const char*>(b.value.bytes.data()),
                                 static_cast<std::streamsize>(b.value.size));
                    const auto t = g.evaluator_truth();
                    truth << n - ns::warmup << ',' << t.previous_latent << ',' << t.latent << ','
                          << t.bias << ',' << t.move_rate << ',' << t.proposed_delta << ',' << t.gap
                          << ',' << t.reflected << ',' << t.stress << '\n';
                    if (n < ns::warmup + ns::score)
                        moves += t.proposed_delta != 0;
                    gaps += t.gap != 0;
                    reflections += t.reflected;
                }
            }
            catalog << f << ",0," << research::provenance::hex(ns::public_key(id)) << ','
                    << ns::total << ',' << research::provenance::hex(hash.finish()) << ',' << moves
                    << ',' << gaps << ',' << reflections << ','
                    << research::provenance::hex(native_hash.finish()) << '\n';
        }
        std::ofstream spec(dir / "generator-contract.txt");
        spec << ns::contract;
        spec.close();
        std::ofstream meta(dir / "metadata.json");
        meta << "{\"source_hash\":\"" << research::source_hash << "\",\"contract_sha256\":\""
             << research::provenance::hex(research::provenance::sha256(ns::contract))
             << "\",\"role\":\"public_conformance_only\",\"families\":8,\"quotes_per_case\":"
             << ns::total
             << ",\"reserved_keys_issued\":0,\"economic_evaluations\":0,\"G2_closed\":false}\n";
        meta.close();
        if (!meta)
            throw std::runtime_error("public metadata");
        std::cout
            << "Public generator conformance only; no reserved activation or economic evaluation\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
