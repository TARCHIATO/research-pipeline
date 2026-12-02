#ifdef NDEBUG
#undef NDEBUG
#endif

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/InterpretationDeliveryCatalogEpochTransaction.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

struct Paths final {
    std::string delivery;
    std::string catalogs;
    std::string chain;
};

Paths paths_for(const char* kind, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_epoch_failure_") + kind + "_" +
          std::to_string(index) + "_" + std::to_string(pid) + "_" +
          std::to_string(nonce))).string();
    return {root + ".delivery", root + ".catalog", root + ".chain"};
}

std::string segment_path(const Paths& paths, std::uint64_t index) {
    const auto value = SegmentedInterpretationDelivery::segment_path(
        paths.delivery, index);
    assert(value);
    return *value;
}

std::string catalog_path(
    const Paths& paths, std::uint64_t epoch,
    std::uint64_t generation) {
    const auto value =
        InterpretationDeliveryCatalogChainAuthority::catalog_artifact_path(
            paths.catalogs, epoch, generation);
    assert(value);
    return *value;
}

void cleanup(const Paths& paths) {
    for (std::uint64_t index = 0; index != 5; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 4; ++epoch) {
        for (std::uint64_t generation = 1; generation != 7; ++generation) {
            const auto path = catalog_path(paths, epoch, generation);
            std::filesystem::remove(path);
            std::filesystem::remove(path + ".tmp");
            std::filesystem::remove(path + ".bak.1");
            std::filesystem::remove(path + ".bak.2");
        }
    }
    std::filesystem::remove(
        paths.delivery + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.chain);
    std::filesystem::remove(paths.chain + ".tmp");
    std::filesystem::remove(paths.chain + ".bak.1");
    std::filesystem::remove(paths.chain + ".bak.2");
}

DeliveryCatalogChainVerificationLimits limits() {
    DeliveryCatalogChainVerificationLimits result;
    result.catalog.delivery.maximum_segments = 2;
    result.catalog.maximum_catalog_bytes =
        InterpretationDeliverySegmentCatalogCodec::header_size +
        2 * InterpretationDeliverySegmentCatalogCodec::descriptor_size +
        InterpretationDeliverySegmentCatalogCodec::footer_size;
    return result;
}

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVEPOCH03");
    assert(session);
    return {FeedId{11}, ChannelId{17}, *session, TradingDay{20261006}};
}

InterpretationDeliveryRecord live(std::uint64_t sequence) {
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event.kinetic_sequence = sequence;
    record.event.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    record.event.event_type = 0xff;
    record.event.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
    record.event.feed_id = source().feed_id;
    record.event.channel_id = source().channel_id;
    record.event.session_id = source().session_id;
    record.event.trading_day = source().trading_day;
    record.event.validity = record.event.validity_before =
        record.event.validity_after =
            static_cast<std::uint8_t>(StateValidity::Valid);
    return record;
}

DeliverySegmentDescriptor segment(
    const Paths& paths, std::uint64_t index, std::uint64_t sequence,
    DeliverySegmentState state,
    const lob::utils::Sha256::Digest& previous = {}) {
    {
        InterpretationDeliveryFileWriter writer(
            segment_path(paths, index), {}, DeliveryFileSyncMode::Full);
        assert(writer.is_open());
        assert(writer.append(live(sequence)));
    }
    const auto inspected = SegmentedInterpretationDelivery::inspect(
        segment_path(paths, index), index, state, previous);
    assert(inspected.status == SegmentedDeliveryStatus::Complete);
    assert(inspected.descriptor);
    return *inspected.descriptor;
}

DeliverySegmentCatalogIdentity publish_catalog(
    const std::string& path, DeliverySegmentCatalog catalog) {
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path, catalog, 1, nullptr, limits().catalog));
    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore_identity(
            path, limits().catalog);
    assert(restored);
    return *restored;
}

void seed(const Paths& paths) {
    cleanup(paths);
    const auto first = segment(
        paths, 0, 100, DeliverySegmentState::Sealed);
    const auto second = segment(
        paths, 1, 101, DeliverySegmentState::Sealed,
        first.content_digest);
    const auto active = segment(
        paths, 2, 102, DeliverySegmentState::Active,
        second.content_digest);
    const auto historical = publish_catalog(
        catalog_path(paths, 0, 2), {2, {first}});
    const auto current = publish_catalog(
        catalog_path(paths, 1, 3), {3, {second, active}});
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1,
        1,
        2,
        3,
        current.artifact_digest,
        historical.artifact_digest,
    };
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
    assert(InterpretationDeliveryCatalogChainFile::write(
        paths.chain, chain, 2, nullptr, limits().chain));
}

void verify_and_converge(
    const Paths& paths, std::uint64_t expected_generation) {
    auto selected =
        InterpretationDeliveryCatalogChainAuthority::select_primary(
            paths.delivery, paths.catalogs, paths.chain, limits());
    assert(selected);
    assert(selected.chain_identity->chain.generation == expected_generation);
    if (expected_generation == 5) {
        const auto completed =
            InterpretationDeliveryCatalogEpochTransaction::execute(
                paths.delivery, paths.catalogs, paths.chain, 2, limits());
        assert(completed);
        selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(selected);
    }
    assert(selected.chain_identity->chain.generation == 6);
    assert(selected.chain_identity->chain.active_epoch_index == 2);
    assert(selected.catalog_identities.size() == 3);
    assert(selected.active_segment_path == segment_path(paths, 3));
}

class FailNthOperation final : public IPersistenceBoundaryObserver {
public:
    FailNthOperation(PersistenceOperation target, std::size_t occurrence)
        : target_(target), occurrence_(occurrence) {}

    void reached(PersistenceBoundary) noexcept override {}

    bool fail(PersistenceOperation operation) noexcept override {
        if (operation != target_) return false;
        ++seen_;
        if (!triggered_ && seen_ == occurrence_) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    PersistenceOperation target_;
    std::size_t occurrence_;
    std::size_t seen_ = 0;
    bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 75;

private:
    PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliveryEpochSuccessorPrepared, 5},
        Case{PersistenceBoundary::DeliveryEpochSealedCatalogPrepared, 5},
        Case{PersistenceBoundary::DeliveryEpochNextCatalogPrepared, 5},
        Case{PersistenceBoundary::DeliveryEpochPreparedGraphVerified, 5},
        Case{PersistenceBoundary::DeliveryEpochChainCommitted, 6},
        Case{PersistenceBoundary::DeliveryEpochAuthorityVerified, 6},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", index);
        seed(paths);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliveryCatalogEpochTransaction::execute(
                paths.delivery, paths.catalogs, paths.chain, 2, limits(),
                &observer);
            ::_exit(90);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_and_converge(paths, cases[index].expected_generation);
        cleanup(paths);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        PersistenceOperation operation;
        std::size_t occurrence;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceOperation::DeliverySuccessorCreate, 1, 5},
        Case{PersistenceOperation::DeliverySuccessorSync, 1, 5},
        Case{PersistenceOperation::DeliverySuccessorClose, 1, 5},
        Case{PersistenceOperation::DeliverySuccessorDirectorySync, 1, 5},
        Case{PersistenceOperation::DeliverySuccessorDirectoryClose, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, 1, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, 2, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, 2, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, 2, 5},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, 2, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, 2, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, 2, 5},
        Case{PersistenceOperation::DeliveryChainTemporaryWrite, 1, 5},
        Case{PersistenceOperation::DeliveryChainTemporarySync, 1, 5},
        Case{PersistenceOperation::DeliveryChainTemporaryClose, 1, 5},
        Case{PersistenceOperation::DeliveryChainBackupRotationRename, 1, 5},
        Case{PersistenceOperation::DeliveryChainPreviousCopy, 1, 5},
        Case{PersistenceOperation::DeliveryChainBackupSync, 1, 5},
        Case{PersistenceOperation::DeliveryChainBackupClose, 1, 5},
        Case{PersistenceOperation::DeliveryChainPublishRename, 1, 5},
        Case{PersistenceOperation::DeliveryChainDirectorySync, 1, 6},
        Case{PersistenceOperation::DeliveryChainDirectoryClose, 1, 6},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", index);
        seed(paths);
        FailNthOperation observer(
            cases[index].operation, cases[index].occurrence);
        const auto result =
            InterpretationDeliveryCatalogEpochTransaction::execute(
                paths.delivery, paths.catalogs, paths.chain, 2, limits(),
                &observer);
        assert(!result);
        assert(observer.triggered());
        verify_and_converge(paths, cases[index].expected_generation);
        cleanup(paths);
    }
}
#endif

}  // namespace

int main() {
#ifndef _WIN32
    test_process_crash_campaign();
    test_returned_io_failure_campaign();
#endif
    return 0;
}
