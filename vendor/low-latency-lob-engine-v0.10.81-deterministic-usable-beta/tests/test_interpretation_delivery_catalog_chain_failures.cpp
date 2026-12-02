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

std::filesystem::path path_for(const char* kind, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
        ("lob_delivery_chain_failure_" + std::to_string(pid) + "_" +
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
    const auto old = chain(1);
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), old, 2));
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), old, 2));
    assert(InterpretationDeliveryCatalogChainFile::restore(path.string()) ==
           old);
    assert(InterpretationDeliveryCatalogChainFile::restore(
               path.string() + ".bak.1") == old);
}

void verify_authority_and_recovery(
    const std::filesystem::path& path,
    std::uint64_t expected_generation) {
    const auto restored =
        InterpretationDeliveryCatalogChainFile::restore(path.string());
    assert(restored && restored->generation == expected_generation);
    const auto recovery = chain(3);
    assert(InterpretationDeliveryCatalogChainFile::write(
        path.string(), recovery, 2));
    assert(InterpretationDeliveryCatalogChainFile::restore(path.string()) ==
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
        Case{PersistenceBoundary::DeliveryChainTemporaryWritten, 1},
        Case{PersistenceBoundary::DeliveryChainTemporarySynced, 1},
        Case{PersistenceBoundary::DeliveryChainTemporaryClosed, 1},
        Case{PersistenceBoundary::DeliveryChainBackupsRotated, 1},
        Case{PersistenceBoundary::DeliveryChainPreviousCopied, 1},
        Case{PersistenceBoundary::DeliveryChainBackupSynced, 1},
        Case{PersistenceBoundary::DeliveryChainPublished, 2},
        Case{PersistenceBoundary::DeliveryChainDirectorySynced, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("crash", index);
        prepare_old_authority(path);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)InterpretationDeliveryCatalogChainFile::write(
                path.string(), chain(2), 2, &observer);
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
        Case{PersistenceOperation::DeliveryChainTemporaryWrite, 1},
        Case{PersistenceOperation::DeliveryChainTemporarySync, 1},
        Case{PersistenceOperation::DeliveryChainTemporaryClose, 1},
        Case{PersistenceOperation::DeliveryChainBackupRotationRename, 1},
        Case{PersistenceOperation::DeliveryChainPreviousCopy, 1},
        Case{PersistenceOperation::DeliveryChainBackupSync, 1},
        Case{PersistenceOperation::DeliveryChainBackupClose, 1},
        Case{PersistenceOperation::DeliveryChainPublishRename, 1},
        Case{PersistenceOperation::DeliveryChainDirectorySync, 2},
        Case{PersistenceOperation::DeliveryChainDirectoryClose, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("io", index);
        prepare_old_authority(path);
        FailOperation observer(cases[index].operation);
        assert(!InterpretationDeliveryCatalogChainFile::write(
            path.string(), chain(2), 2, &observer));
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
