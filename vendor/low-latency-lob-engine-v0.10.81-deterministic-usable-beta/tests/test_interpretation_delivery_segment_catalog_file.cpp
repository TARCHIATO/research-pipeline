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

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;
using lob::utils::Sha256;

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVFILE001");
    assert(session);
    return {FeedId{3}, ChannelId{9}, *session, TradingDay{20261004}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

DeliverySegmentCatalog catalog(std::uint64_t generation) {
    DeliverySegmentDescriptor sealed;
    sealed.segment_index = 4;
    sealed.state = DeliverySegmentState::Sealed;
    sealed.committed_bytes = 1000;
    sealed.record_count = 4;
    sealed.transaction_count = 1;
    sealed.first_source = sealed.last_source = source();
    sealed.first_kinetic_sequence = 20;
    sealed.last_kinetic_sequence = 21;
    sealed.starts_with_snapshot = true;
    sealed.content_digest = digest(1);
    sealed.previous_segment_digest = digest(80);

    DeliverySegmentDescriptor active;
    active.segment_index = 5;
    active.state = DeliverySegmentState::Active;
    active.content_digest = Sha256{}.finish();
    active.previous_segment_digest = sealed.content_digest;
    return {generation, {sealed, active}};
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
        (std::string("lob_delivery_catalog_") + suffix + "_" +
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
        std::ofstream stale(path.string() + ".tmp",
                            std::ios::binary | std::ios::trunc);
        stale << "stale incomplete catalog";
    }

    RecordingObserver first_observer;
    const auto first = catalog(1);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), first, 2, &first_observer));
    assert(!std::filesystem::exists(path.string() + ".tmp"));
    assert(InterpretationDeliverySegmentCatalogFile::restore(path.string()) ==
           first);
    const auto identity =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path.string());
    assert(identity && identity->catalog == first);
    assert(identity->artifact_digest ==
           InterpretationDeliverySegmentCatalogCodec::artifact_digest(first));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryCatalogTemporaryWritten));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryCatalogTemporarySynced));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryCatalogTemporaryClosed));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryCatalogBackupsRotated));
    assert(first_observer.saw(PersistenceBoundary::DeliveryCatalogPublished));
    assert(first_observer.saw(
        PersistenceBoundary::DeliveryCatalogDirectorySynced));

#ifndef _WIN32
    struct stat metadata {};
    assert(::stat(path.c_str(), &metadata) == 0);
    assert((metadata.st_mode & 0777) == 0600);
#endif

    RecordingObserver second_observer;
    const auto second = catalog(2);
    const auto third = catalog(3);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), second, 2, &second_observer));
    assert(second_observer.saw(
        PersistenceBoundary::DeliveryCatalogPreviousCopied));
    assert(second_observer.saw(
        PersistenceBoundary::DeliveryCatalogBackupSynced));
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), third, 2));
    assert(InterpretationDeliverySegmentCatalogFile::restore(path.string()) ==
           third);
    assert(InterpretationDeliverySegmentCatalogFile::restore(
               path.string() + ".bak.1") == second);
    assert(InterpretationDeliverySegmentCatalogFile::restore(
               path.string() + ".bak.2") == first);
    remove_artifacts(path);
}

void test_invalid_inputs_and_bounded_restore() {
    const auto path = path_for("invalid");
    remove_artifacts(path);
    assert(!InterpretationDeliverySegmentCatalogFile::write("", catalog(1)));
    assert(!InterpretationDeliverySegmentCatalogFile::write(
        std::string("bad\0path", 8), catalog(1)));
    assert(!InterpretationDeliverySegmentCatalogFile::write(
        path.string(), catalog(1), 0));
    assert(!InterpretationDeliverySegmentCatalogFile::write(
        path.string(), catalog(1),
        InterpretationDeliverySegmentCatalogFile::maximum_retention_count + 1));

    auto invalid = catalog(1);
    invalid.segments[1].previous_segment_digest = digest(70);
    assert(!InterpretationDeliverySegmentCatalogFile::write(
        path.string(), invalid));

    DeliverySegmentCatalogCodecLimits limits;
    limits.maximum_catalog_bytes = 64;
    assert(!InterpretationDeliverySegmentCatalogFile::write(
        path.string(), catalog(1), 2, nullptr, limits));
    assert(!InterpretationDeliverySegmentCatalogFile::restore(path.string()));

    {
        std::ofstream oversized(path, std::ios::binary | std::ios::trunc);
        oversized << std::string(65, 'x');
    }
    assert(!InterpretationDeliverySegmentCatalogFile::restore(
        path.string(), limits));

    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), catalog(1)));
    {
        std::fstream corrupt(path, std::ios::binary | std::ios::in |
                                       std::ios::out);
        assert(corrupt);
        corrupt.seekp(50);
        corrupt.put(static_cast<char>(0xff));
        assert(corrupt);
    }
    assert(!InterpretationDeliverySegmentCatalogFile::restore(path.string()));
    remove_artifacts(path);
}

}  // namespace

int main() {
    test_synced_publication_identity_and_retention();
    test_invalid_inputs_and_bounded_restore();
    return 0;
}
