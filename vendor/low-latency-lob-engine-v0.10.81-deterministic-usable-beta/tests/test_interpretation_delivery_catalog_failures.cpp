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

#include "core/InterpretationDeliverySegmentCatalog.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;
using lob::utils::Sha256;

SourceIdentity source() {
    const auto session = SessionId::from_text("DLVFAIL001");
    assert(session);
    return {FeedId{4}, ChannelId{11}, *session, TradingDay{20261004}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index)
        value[index] = static_cast<std::uint8_t>(seed + index);
    return value;
}

DeliverySegmentCatalog catalog(std::uint64_t generation) {
    DeliverySegmentDescriptor sealed;
    sealed.segment_index = 7;
    sealed.state = DeliverySegmentState::Sealed;
    sealed.committed_bytes = 1200;
    sealed.record_count = 5;
    sealed.transaction_count = 1;
    sealed.first_source = sealed.last_source = source();
    sealed.first_kinetic_sequence = 30;
    sealed.last_kinetic_sequence = 32;
    sealed.starts_with_snapshot = true;
    sealed.content_digest = digest(1);
    sealed.previous_segment_digest = digest(80);

    DeliverySegmentDescriptor active;
    active.segment_index = 8;
    active.state = DeliverySegmentState::Active;
    active.content_digest = Sha256{}.finish();
    active.previous_segment_digest = sealed.content_digest;
    return {generation, {sealed, active}};
}

std::filesystem::path path_for(const char* kind, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
        ("lob_delivery_catalog_failure_" + std::to_string(pid) + "_" +
         std::to_string(nonce) + "_" + kind + "_" +
         std::to_string(index));
}

void remove_artifacts(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".tmp");
    std::filesystem::remove(path.string() + ".bak.1");
    std::filesystem::remove(path.string() + ".bak.2");
}

void prepare_old_authority(const std::filesystem::path& path) {
    remove_artifacts(path);
    const auto old = catalog(1);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), old, 2));
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), old, 2));
    assert(InterpretationDeliverySegmentCatalogFile::restore(path.string()) ==
           old);
    assert(InterpretationDeliverySegmentCatalogFile::restore(
               path.string() + ".bak.1") == old);
}

void verify_authority_and_recovery(
    const std::filesystem::path& path,
    std::uint64_t expected_generation) {
    const auto restored =
        InterpretationDeliverySegmentCatalogFile::restore(path.string());
    assert(restored && restored->generation == expected_generation);
    const auto recovery = catalog(3);
    assert(InterpretationDeliverySegmentCatalogFile::write(
        path.string(), recovery, 2));
    assert(InterpretationDeliverySegmentCatalogFile::restore(path.string()) ==
           recovery);
    assert(!std::filesystem::exists(path.string() + ".tmp"));
}

class FailOperation final : public IPersistenceBoundaryObserver {
public:
    explicit FailOperation(PersistenceOperation target) : target_(target) {}

    void reached(PersistenceBoundary) noexcept override {}

    bool fail(PersistenceOperation operation) noexcept override {
        if (!triggered_ && operation == target_) {
            triggered_ = true;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    PersistenceOperation target_;
    bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 74;

private:
    PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliveryCatalogTemporaryWritten, 1},
        Case{PersistenceBoundary::DeliveryCatalogTemporarySynced, 1},
        Case{PersistenceBoundary::DeliveryCatalogTemporaryClosed, 1},
        Case{PersistenceBoundary::DeliveryCatalogBackupsRotated, 1},
        Case{PersistenceBoundary::DeliveryCatalogPreviousCopied, 1},
        Case{PersistenceBoundary::DeliveryCatalogBackupSynced, 1},
        Case{PersistenceBoundary::DeliveryCatalogPublished, 2},
        Case{PersistenceBoundary::DeliveryCatalogDirectorySynced, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("crash", index);
        prepare_old_authority(path);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliverySegmentCatalogFile::write(
                path.string(), catalog(2), 2, &observer);
            ::_exit(90);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_authority_and_recovery(
            path, cases[index].expected_generation);
        remove_artifacts(path);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        PersistenceOperation operation;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, 1},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, 1},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupRotationRename, 1},
        Case{PersistenceOperation::DeliveryCatalogPreviousCopy, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupSync, 1},
        Case{PersistenceOperation::DeliveryCatalogBackupClose, 1},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, 1},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, 2},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("io", index);
        prepare_old_authority(path);
        FailOperation observer(cases[index].operation);
        assert(!InterpretationDeliverySegmentCatalogFile::write(
            path.string(), catalog(2), 2, &observer));
        assert(observer.triggered());
        verify_authority_and_recovery(
            path, cases[index].expected_generation);
        remove_artifacts(path);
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
