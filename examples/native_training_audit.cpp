#include "research/build.hpp"
#include "research/native_training.hpp"
#include <fstream>
#include <iostream>
using namespace research;
namespace nt = native_training;
namespace nr = native_run;
namespace nd = native_design;
int main(int argc, char** argv) {
    try {
        if (argc != 3 || std::filesystem::exists(argv[1]))
            return 2;
        const std::filesystem::path out = argv[1], frozen = argv[2];
        const auto external = nd::file_hash(frozen / "design.txt");
        std::filesystem::create_directory(out);
        auto session = nr::Session::create_fixture(out / "session", frozen, external);
        auto trainer = std::make_unique<nt::Trainer>(*session);
        std::ofstream cases(out / "cases.csv");
        cases.exceptions(std::ios::failbit | std::ios::badbit);
        cases << "family,ordinal,epoch,cutoff,quotes,frames,requests,samples,config,quote_hash,"
                 "frame_hash,row_hash\n";
        for (unsigned i = 0; i < 12; ++i) {
            const auto c = trainer->collect_next();
            cases << c.id.family << ',' << c.id.ordinal << ',' << c.epoch.value << ','
                  << c.cutoff.value << ',' << c.quotes << ',' << c.frames << ',' << c.requests
                  << ',' << c.samples << ',' << provenance::hex(c.config) << ','
                  << provenance::hex(c.quote_hash) << ',' << provenance::hex(c.frame_hash) << ','
                  << provenance::hex(c.row_hash) << '\n';
            std::cout << "063 native case " << i + 1 << "/12, mature rows " << c.samples
                      << std::endl;
            if (i == 5) {
                trainer.reset();
                session.reset();
                session = nr::Session::open_fixture(out / "session", frozen, external);
                trainer = std::make_unique<nt::Trainer>(*session);
                if (trainer->samples() != 53400)
                    throw std::runtime_error("063 completed prefix recovery");
            }
        }
        cases.close();
        trainer.reset();
        session.reset();
        session = nr::Session::open_fixture(out / "session", frozen, external);
        trainer = std::make_unique<nt::Trainer>(*session);
        trainer->seal();
        const auto rows = trainer->row_digest();
        const auto dataset = session->state().training;
        std::ofstream fits(out / "fits.csv");
        fits << "slot,samples,training_until,dataset,rows,model,envelope\n";
        std::filesystem::create_directory(out / "models");
        for (unsigned slot = 0; slot < 3; ++slot) {
            const auto fitted = trainer->fit(slot);
            const auto v = fitted.view();
            std::ofstream file(out / "models" / (std::to_string(slot) + ".model"),
                               std::ios::binary);
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file << v.model;
            file.close();
            fits << slot << ',' << v.proof.samples << ',' << v.proof.training_until << ','
                 << provenance::hex(v.proof.dataset) << ',' << provenance::hex(v.proof.rows) << ','
                 << provenance::hex(v.proof.model) << ','
                 << provenance::hex(provenance::sha256(fitted.bytes())) << '\n';
            std::cout << "063 actual ridge fit " << slot + 1 << "/3 complete" << std::endl;
        }
        fits.close();
        session->begin_validation_verified();
        const auto state = session->state();
        const auto owned = session->owned_bytes();
        trainer.reset();
        session.reset();
        session = nr::Session::open_fixture(out / "session", frozen, external);
        if (session->state() != state)
            throw std::runtime_error("063 model envelope recovery");
        std::ofstream meta(out / "metadata.json");
        meta.exceptions(std::ios::failbit | std::ios::badbit);
        meta
            << "{\"source_hash\":\"" << source_hash << "\",\"build_contract\":\""
            << build_contract_hash << "\",\"external\":\"" << provenance::hex(external)
            << "\",\"dataset\":\"" << provenance::hex(dataset) << "\",\"rows\":\""
            << provenance::hex(rows)
            << "\",\"public_fixture\":true,\"cases\":12,\"quotes\":967632,\"requests\":120000,"
               "\"mature_rows\":106800,\"unmature_requests\":13200,\"actual_fits\":3,\"session_"
               "records\":"
            << state.sequence << ",\"session_phase\":" << static_cast<unsigned>(state.phase)
            << ",\"session_owned_bytes\":" << owned
            << ",\"completed_prefix_reopens\":2,\"verified_validation\":true,\"validation_quotes\":"
               "0,\"reserved_activation\":false,\"bootstrap\":false,\"G2_closed\":false}\n";
        std::ofstream(out / "contract.txt") << nt::contract;
        std::cout << "063 actual train fits persisted; no validation or reserved evaluation\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
