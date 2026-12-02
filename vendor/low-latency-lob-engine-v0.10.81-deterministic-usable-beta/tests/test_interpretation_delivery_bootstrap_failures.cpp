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

#include "core/InterpretationDeliverySegmentAuthority.h"
#include "core/InterpretationDeliverySegmentBootstrap.h"
#include "core/InterpretationDeliverySegmentRotation.h"

namespace {

using namespace core;
using namespace core::interpretation;

#ifndef _WIN32

struct Paths final {
    std::string base;
    std::string catalog;
};

Paths paths_for(const char* campaign, std::size_t index) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto base =
        (std::filesystem::temp_directory_path() /
         (std::string("lob_delivery_bootstrap_failure_") + campaign + "_" +
          std::to_string(::getpid()) + "_" + std::to_string(nonce) + "_" +
          std::to_string(index))).string();
    return {base, base + ".catalog"};
}

std::string segment_path(const std::string& base, std::uint64_t index) {
    const auto path =
        SegmentedInterpretationDelivery::segment_path(base, index);
    assert(path);
    return *path;
}

void remove_artifacts(const Paths& paths) {
    for (std::uint64_t index = 0; index != 2; ++index)
        std::filesystem::remove(segment_path(paths.base, index));
    std::filesystem::remove(
        paths.base + InterpretationDeliverySegmentRotation::guard_suffix);
    std::filesystem::remove(paths.catalog);
    std::filesystem::remove(paths.catalog + ".tmp");
    for (std::size_t index = 1; index <= 3; ++index)
        std::filesystem::remove(
            paths.catalog + ".bak." + std::to_string(index));
}

void verify_retry(const Paths& paths, bool expected_existing) {
    const auto retry = InterpretationDeliverySegmentBootstrap::initialize(
        paths.base, paths.catalog);
    assert(retry);
    assert(retry.status ==
           (expected_existing
                ? DeliverySegmentBootstrapStatus::ExistingAuthority
                : DeliverySegmentBootstrapStatus::Initialized));
    assert(retry.catalog_identity->catalog.generation == 1);
    assert(retry.catalog_identity->catalog.segments.size() == 1);
    assert(retry.catalog_identity->catalog.segments[0].record_count == 0);
    assert(retry.active_path == segment_path(paths.base, 0));
    const auto selected =
        InterpretationDeliverySegmentAuthority::select_primary(
            paths.base, paths.catalog);
    assert(selected);
    assert(selected.catalog_identity == retry.catalog_identity);
    assert(selected.observed_active->record_count == 0);
    assert(!std::filesystem::exists(paths.catalog + ".tmp"));
}

class ExitAtBoundary final : public IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

    void reached(PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }

    static constexpr int exit_code = 87;

private:
    PersistenceBoundary target_;
};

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

void test_process_crash_campaign() {
    struct Case final {
        PersistenceBoundary boundary;
        bool expected_existing;
    };
    constexpr std::array cases{
        Case{PersistenceBoundary::DeliveryBootstrapSegmentCreated, false},
        Case{PersistenceBoundary::DeliveryBootstrapSegmentSynced, false},
        Case{PersistenceBoundary::DeliveryBootstrapSegmentClosed, false},
        Case{PersistenceBoundary::DeliveryBootstrapSegmentDirectorySynced,
             false},
        Case{PersistenceBoundary::DeliveryCatalogTemporaryWritten, false},
        Case{PersistenceBoundary::DeliveryCatalogTemporarySynced, false},
        Case{PersistenceBoundary::DeliveryCatalogTemporaryClosed, false},
        Case{PersistenceBoundary::DeliveryCatalogBackupsRotated, false},
        Case{PersistenceBoundary::DeliveryCatalogPublished, true},
        Case{PersistenceBoundary::DeliveryCatalogDirectorySynced, true},
        Case{PersistenceBoundary::DeliveryBootstrapCatalogPublished, true},
        Case{PersistenceBoundary::DeliveryBootstrapVerified, true},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("crash", index);
        remove_artifacts(paths);
        const auto child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog, 2, {}, &observer);
            ::_exit(98);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_retry(paths, cases[index].expected_existing);
        remove_artifacts(paths);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        PersistenceOperation operation;
        bool expected_existing;
    };
    constexpr std::array cases{
        Case{PersistenceOperation::DeliveryBootstrapSegmentCreate, false},
        Case{PersistenceOperation::DeliveryBootstrapSegmentSync, false},
        Case{PersistenceOperation::DeliveryBootstrapSegmentClose, false},
        Case{PersistenceOperation::DeliveryBootstrapSegmentDirectorySync,
             false},
        Case{PersistenceOperation::DeliveryBootstrapSegmentDirectoryClose,
             false},
        Case{PersistenceOperation::DeliveryCatalogTemporaryWrite, false},
        Case{PersistenceOperation::DeliveryCatalogTemporarySync, false},
        Case{PersistenceOperation::DeliveryCatalogTemporaryClose, false},
        Case{PersistenceOperation::DeliveryCatalogPublishRename, false},
        Case{PersistenceOperation::DeliveryCatalogDirectorySync, true},
        Case{PersistenceOperation::DeliveryCatalogDirectoryClose, true},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto paths = paths_for("io", index);
        remove_artifacts(paths);
        FailOperation observer(cases[index].operation);
        const auto result =
            InterpretationDeliverySegmentBootstrap::initialize(
                paths.base, paths.catalog, 2, {}, &observer);
        assert(!result);
        assert(observer.triggered());
        verify_retry(paths, cases[index].expected_existing);
        remove_artifacts(paths);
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
