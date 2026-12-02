#ifdef NDEBUG
#undef NDEBUG
#endif

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryCatalogChainFile.h"

namespace {

using namespace core;
using namespace core::interpretation;
using Digest = lob::utils::Sha256::Digest;

Digest digest(std::uint8_t seed) {
    Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

DeliveryCatalogChain chain(std::uint64_t generation) {
    const auto first = digest(1);
    return {
        generation,
        {{0, 0, 2, 7, first, {}}},
        1,
        2,
        1,
        8,
        digest(41),
        first,
    };
}

std::filesystem::path path_for(const char* suffix) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
        (std::string("lob_delivery_chain_") + suffix + "_" +
         std::to_string(pid) + "_" + std::to_string(nonce));
}

void remove_artifacts(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            path.string() + ".bak." + std::to_string(index));
}

class RecordingObserver final : public IPersistenceBoundaryObserver {
public:
    void reached(PersistenceBoundary boundary) noexcept override {
        boundaries.push_back(boundary);
    }

    [[nodiscard]] bool saw(PersistenceBoundary boundary) const {
        return std::find(boundaries.begin(), boundaries.end(), boundary) !=
               boundaries.end();
    }

    std::vector<PersistenceBoundary> boundaries;
};

void test_synced_publication_identity_and_retention() {
    const auto path = path_for("retention");
    remove_artifacts(path);
    {
        std::ofstream stale(
            path.string() + ".tmp", std::ios::binary | std::ios::trunc);
        stale << "stale incomplete chain";
    }

    RecordingObserver first_observer;
    const auto first = chain(1);
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), first, 2, &first_observer));
    assert(!std::filesystem::exists(path.string() + ".tmp"));
    assert(InterpretationDeliveryCatalogChainFile::restore(path.string()) ==
           first);
    const auto identity =
        InterpretationDeliveryCatalogChainFile::restore_identity(
            path.string());
    assert(identity && identity->chain == first);
    assert(identity->artifact_digest ==
           InterpretationDeliveryCatalogChainCodec::artifact_digest(first));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryChainTemporaryWritten));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryChainTemporarySynced));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryChainTemporaryClosed));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryChainBackupsRotated));
    assert(first_observer.saw(PersistenceBoundary::DeliveryChainPublished));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryChainDirectorySynced));

#ifndef _WIN32
    struct stat metadata {};
    assert(::stat(path.c_str(), &metadata) == 0);
    assert((metadata.st_mode & 0777) == 0600);
#endif

    RecordingObserver second_observer;
    const auto second = chain(2);
    const auto third = chain(3);
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), second, 2, &second_observer));
    assert(second_observer.saw(
        PersistenceBoundary::DeliveryChainPreviousCopied));
    assert(second_observer.saw(
        PersistenceBoundary::DeliveryChainBackupSynced));
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), third, 2));
    assert(InterpretationDeliveryCatalogChainFile::restore(path.string()) ==
           third);
    assert(InterpretationDeliveryCatalogChainFile::restore(
               path.string() + ".bak.1") == second);
    assert(InterpretationDeliveryCatalogChainFile::restore(
               path.string() + ".bak.2") == first);
    remove_artifacts(path);
}

void test_invalid_inputs_and_bounded_restore() {
    const auto path = path_for("invalid");
    remove_artifacts(path);
    assert(!InterpretationDeliveryCatalogChainFile::write("", chain(1)));
    assert(!InterpretationDeliveryCatalogChainFile::write(
        std::string("bad\0path", 8), chain(1)));
    assert(!InterpretationDeliveryCatalogChainFile::write(
        path.string(), chain(1), 0));
    assert(!InterpretationDeliveryCatalogChainFile::write(
        path.string(), chain(1),
        InterpretationDeliveryCatalogChainFile::maximum_retention_count + 1));

    auto invalid = chain(1);
    invalid.active_previous_catalog_digest = digest(99);
    assert(!InterpretationDeliveryCatalogChainFile::write(
        path.string(), invalid));

    DeliveryCatalogChainLimits limits;
    limits.maximum_chain_bytes = 64;
    assert(!InterpretationDeliveryCatalogChainFile::write(
        path.string(), chain(1), 2, nullptr, limits));
    assert(!InterpretationDeliveryCatalogChainFile::restore(path.string()));
    {
        std::ofstream oversized(path, std::ios::binary | std::ios::trunc);
        oversized << std::string(65, 'x');
    }
    assert(!InterpretationDeliveryCatalogChainFile::restore(
        path.string(), limits));

    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), chain(1)));
    {
        std::fstream corrupt(
            path, std::ios::binary | std::ios::in | std::ios::out);
        assert(corrupt);
        corrupt.seekp(150);
        corrupt.put(static_cast<char>(0xff));
        assert(corrupt);
    }
    assert(!InterpretationDeliveryCatalogChainFile::restore(path.string()));
    remove_artifacts(path);
}

}  // namespace

int main() {
    test_synced_publication_identity_and_retention();
    test_invalid_inputs_and_bounded_restore();
    return 0;
}
