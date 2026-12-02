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

#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"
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
         (std::string("lob_chain_rotation_failure_") + kind + "_" +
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
    for (std::uint64_t index = 0; index != 4; ++index)
        std::filesystem::remove(segment_path(paths, index));
    for (std::uint64_t epoch = 0; epoch != 3; ++epoch) {
        for (std::uint64_t generation = 1; generation != 6; ++generation) {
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
    const auto session = SessionId::from_text("DLVCHAIN04");
    assert(session);
    return {FeedId{13}, ChannelId{23}, *session, TradingDay{20261008}};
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
    const auto historical_segment = segment(
        paths, 0, 100, DeliverySegmentState::Sealed);
    const auto active_segment = segment(
        paths, 1, 101, DeliverySegmentState::Active,
        historical_segment.content_digest);
    const auto historical = publish_catalog(
        catalog_path(paths, 0, 2), {2, {historical_segment}});
    const auto active = publish_catalog(
        catalog_path(paths, 1, 3), {3, {active_segment}});
    const DeliveryCatalogChain chain{
        5,
        {{0, 0, 1, 2, historical.artifact_digest, {}}},
        1,
        1,
        1,
        3,
        active.artifact_digest,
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
            InterpretationDeliveryCatalogChainRotationTransaction::execute(
                paths.delivery, paths.catalogs, paths.chain, 2, limits());
        assert(completed);
        selected =
            InterpretationDeliveryCatalogChainAuthority::select_primary(
                paths.delivery, paths.catalogs, paths.chain, limits());
        assert(selected);
    }
    assert(selected.chain_identity->chain.generation == 6);
    assert(selected.chain_identity->chain.active_epoch_index == 1);
    assert(selected.chain_identity->chain.active_segment_count == 2);
    assert(selected.chain_identity->chain.active_catalog_generation == 4);
    assert(selected.catalog_identities.size() == 2);
    assert(selected.active_catalog_path == catalog_path(paths, 1, 4));
    assert(selected.active_segment_path == segment_path(paths, 2));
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

    static constexpr int exit_code = 76;

private:
    PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliveryChainRotationSuccessorPrepared, 5},
        Case{PersistenceBoundary::DeliveryChainRotationCatalogPrepared, 5},
        Case{PersistenceBoundary::DeliveryChainRotationGraphVerified, 5},
        Case{PersistenceBoundary::DeliveryChainRotationChainCommitted, 6},
        Case{PersistenceBoundary::DeliveryChainRotationAuthorityVerified, 6},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", index);
        seed(paths);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliveryCatalogChainRotationTransaction::execute(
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
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceOperation::DeliverySuccessorCreate, 5},
        Case{PersistenceOperation::DeliverySuccessorSync, 5},
        Case{PersistenceOperation::DeliverySuccessorClose, 5},
        Case{PersistenceOperation::DeliverySuccessorDirectorySync, 5},
        Case{PersistenceOperation::DeliverySuccessorDirectoryClose, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, 5},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, 5},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, 5},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, 5},
        Case{PersistenceOperation::DeliveryChainTemporaryWrite, 5},
        Case{PersistenceOperation::DeliveryChainTemporarySync, 5},
        Case{PersistenceOperation::DeliveryChainTemporaryClose, 5},
        Case{PersistenceOperation::DeliveryChainBackupRotationRename, 5},
        Case{PersistenceOperation::DeliveryChainPreviousCopy, 5},
        Case{PersistenceOperation::DeliveryChainBackupSync, 5},
        Case{PersistenceOperation::DeliveryChainBackupClose, 5},
        Case{PersistenceOperation::DeliveryChainPublishRename, 5},
        Case{PersistenceOperation::DeliveryChainDirectorySync, 6},
        Case{PersistenceOperation::DeliveryChainDirectoryClose, 6},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", index);
        seed(paths);
        FailNthOperation observer(cases[index].operation, 1);
        const auto result =
            InterpretationDeliveryCatalogChainRotationTransaction::execute(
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
