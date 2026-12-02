#include "../scenarios/run_fixture.hpp"
#include "research/build.hpp"
#include <fstream>
#include <iostream>
using namespace research;
namespace nr = native_run;
namespace nd = native_design;
namespace fx = qualification::run;
struct Tape {
    std::ofstream events, payloads;
    static void sink(void* p, const nr::Event& e, std::string_view bytes) {
        auto& t = *static_cast<Tape*>(p);
        t.events << nr::encode(e);
        for (unsigned i = 0; i < 8; ++i)
            t.payloads.put(
                static_cast<char>((static_cast<std::uint64_t>(bytes.size()) >> (8 * i)) & 255U));
        t.payloads << bytes;
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 3 || std::filesystem::exists(argv[1]))
            return 2;
        const std::filesystem::path out = argv[1], frozen = argv[2];
        std::filesystem::create_directory(out);
        const auto external = nd::file_hash(frozen / "design.txt");
        auto s = nr::Session::create_fixture(out / "session", frozen, external);
        s->begin_train();
        std::ofstream source(out / "source_controls.csv");
        source.exceptions(std::ios::failbit | std::ios::badbit);
        source << "family,ordinal,epoch,quotes,sha256\n";
        for (unsigned f = 0; f < 3; ++f)
            for (unsigned n = 0; n < 4; ++n) {
                nr::Case c{nd::Cohort::train, f, n, 0};
                s->issue(c);
                provenance::Sha256 h;
                for (unsigned i = 0; i < native_scenario::total; ++i) {
                    const auto q = s->next();
                    if (!q)
                        throw std::runtime_error("062 early source");
                    const auto b = native_scenario::encode(q.value);
                    if (!b || h.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                                        b.value.size}) != Status::ok)
                        throw std::runtime_error("062 quote codec");
                }
                if (s->next())
                    throw std::runtime_error("062 extra source");
                const auto digest = provenance::hex(h.finish());
                const auto data = "PUBLIC_SOURCE_CONTROL062 " + std::to_string(f) + " " +
                                  std::to_string(n) + " 80636 " + digest + "\n";
                s->complete_train(c, data);
                source << f << ',' << n << ',' << nd::epoch(c.cohort, f, n).value.value << ",80636,"
                       << digest << '\n';
            }
        source.close();
        s->seal_training();
        bool rejected_model{};
        for (unsigned slot = 0; slot < 3; ++slot) {
            s->issue_fit(slot);
            if (slot == 0) {
                auto bad = qualification::design::model(1);
                try {
                    s->complete_fit(
                        0, std::as_bytes(std::span(bad.artifact().data(), bad.artifact().size())));
                } catch (const std::exception&) {
                    rejected_model = true;
                }
            }
            auto model = qualification::design::model(slot);
            s->complete_fit(
                slot, std::as_bytes(std::span(model.artifact().data(), model.artifact().size())));
        }
        s->begin_validation();
        const auto before = s->state();
        const auto owned = s->owned_bytes();
        s.reset();
        s = nr::Session::open_fixture(out / "session", frozen, external);
        if (before != s->state() || !rejected_model)
            throw std::runtime_error("062 session replay");
        Tape tape{std::ofstream(out / "scalar-events.bin", std::ios::binary),
                  std::ofstream(out / "scalar-payloads.bin", std::ios::binary)};
        tape.events.exceptions(std::ios::failbit | std::ios::badbit);
        tape.payloads.exceptions(std::ios::failbit | std::ios::badbit);
        nr::Machine m;
        fx::rehearse(m, &Tape::sink, &tape);
        const auto& state = m.state();
        std::ofstream meta(out / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta << "{\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
             << build_contract_hash << "\",\"external\":\"" << provenance::hex(external)
             << "\",\"public_fixture\":true,\"source_controls\":12,\"source_quotes\":967632,"
                "\"session_records\":"
             << before.sequence << ",\"session_phase\":" << static_cast<unsigned>(before.phase)
             << ",\"session_owned_bytes\":" << owned << ",\"scalar_records\":" << state.sequence
             << ",\"scalar_selected\":" << state.candidate
             << ",\"scalar_baseline\":" << state.baseline
             << ",\"scalar_phase\":" << static_cast<unsigned>(state.phase)
             << ",\"rejected_wrong_recipe\":true,\"actual_fits\":0,\"reserved_activation\":false,"
                "\"bootstrap\":false,\"G2_closed\":false}\n";
        std::ofstream(out / "contract.txt") << nr::contract;
        std::cout << "062 public session and scalar phase controls complete\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
