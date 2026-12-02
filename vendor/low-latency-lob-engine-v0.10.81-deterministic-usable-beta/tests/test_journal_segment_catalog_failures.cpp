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

#include "core/JournalSegmentCatalog.h"

namespace {

using core::journal::JournalSegmentCatalog;
using core::journal::JournalSegmentCatalogFile;
using core::journal::JournalSegmentDescriptor;
using core::journal::JournalSegmentState;
using lob::domain::ChannelId;
using lob::domain::FeedId;
using lob::domain::SessionId;
using lob::domain::SourceIdentity;
using lob::domain::TradingDay;
using lob::utils::Sha256;

SourceIdentity source() {
    const auto session = SessionId::from_text("SEGFAIL001");
    assert(session);
    return {FeedId{1}, ChannelId{4}, *session, TradingDay{20260822}};
}

Sha256::Digest digest(std::uint8_t seed) {
    Sha256::Digest value{};
    for (std::size_t index = 0; index < value.size(); ++index) {
        value[index] = static_cast<std::uint8_t>(seed + index);
    }
    return value;
}

JournalSegmentDescriptor segment(
    std::uint64_t id, JournalSegmentState state, std::uint64_t first,
    std::uint64_t count, const Sha256::Digest& content,
    const Sha256::Digest& previous) {
    return {id, state, 1000 + count, count, first, first + count - 1,
            source(), content, previous};
}

JournalSegmentCatalog catalog(std::uint64_t generation) {
    const auto anchor = digest(91);
    const auto sealed = digest(1);
    return {generation,
            {segment(7, JournalSegmentState::Sealed, 100, 10, sealed, anchor),
             segment(8, JournalSegmentState::Active, 110, 5, digest(33),
                     sealed)}};
}

std::filesystem::path path_for(const char* name, std::size_t index) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("lob_catalog_failure_" + std::to_string(pid) + "_" +
            std::to_string(nonce) + "_" + name + "_" +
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
    assert(JournalSegmentCatalogFile::write(path.string(), old, 2));
    assert(JournalSegmentCatalogFile::write(path.string(), old, 2));
    assert(JournalSegmentCatalogFile::restore(path.string()) == old);
    assert(JournalSegmentCatalogFile::restore(path.string() + ".bak.1") ==
           old);
}

void verify_authority_and_recovery(const std::filesystem::path& path,
                                   std::uint64_t expected_generation) {
    const auto restored = JournalSegmentCatalogFile::restore(path.string());
    assert(restored && restored->generation == expected_generation);
    const auto recovery = catalog(3);
    assert(JournalSegmentCatalogFile::write(path.string(), recovery, 2));
    assert(JournalSegmentCatalogFile::restore(path.string()) == recovery);
    assert(!std::filesystem::exists(path.string() + ".tmp"));
}

class FailOperation final : public core::IPersistenceBoundaryObserver {
public:
    explicit FailOperation(core::PersistenceOperation target) : target_(target) {}

    void reached(core::PersistenceBoundary) noexcept override {}
    bool fail(core::PersistenceOperation operation) noexcept override {
        if (!triggered_ && operation == target_) {
            triggered_ = true;
            return true;
        }
        return false;
    }
    [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
    core::PersistenceOperation target_;
    bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
    explicit ExitAtBoundary(core::PersistenceBoundary target) : target_(target) {}

    void reached(core::PersistenceBoundary boundary) noexcept override {
        if (boundary == target_) ::_exit(exit_code);
    }
    static constexpr int exit_code = 74;

private:
    core::PersistenceBoundary target_;
};

void test_process_crash_campaign() {
    struct Case final {
        core::PersistenceBoundary boundary;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{core::PersistenceBoundary::JournalCatalogTemporaryWritten, 1},
        Case{core::PersistenceBoundary::JournalCatalogTemporarySynced, 1},
        Case{core::PersistenceBoundary::JournalCatalogTemporaryClosed, 1},
        Case{core::PersistenceBoundary::JournalCatalogBackupsRotated, 1},
        Case{core::PersistenceBoundary::JournalCatalogPreviousCopied, 1},
        Case{core::PersistenceBoundary::JournalCatalogBackupSynced, 1},
        Case{core::PersistenceBoundary::JournalCatalogPublished, 2},
        Case{core::PersistenceBoundary::JournalCatalogDirectorySynced, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("crash", index);
        prepare_old_authority(path);
        const pid_t child = ::fork();
        assert(child >= 0);
        if (child == 0) {
            ExitAtBoundary observer(cases[index].boundary);
            (void)JournalSegmentCatalogFile::write(
                path.string(), catalog(2), 2, &observer);
            ::_exit(90);
        }
        int status = 0;
        assert(::waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status));
        assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
        verify_authority_and_recovery(path, cases[index].expected_generation);
        remove_artifacts(path);
    }
}

void test_returned_io_failure_campaign() {
    struct Case final {
        core::PersistenceOperation operation;
        std::uint64_t expected_generation;
    };
    constexpr std::array cases{
        Case{core::PersistenceOperation::JournalCatalogTemporaryWrite, 1},
        Case{core::PersistenceOperation::JournalCatalogTemporarySync, 1},
        Case{core::PersistenceOperation::JournalCatalogTemporaryClose, 1},
        Case{core::PersistenceOperation::JournalCatalogBackupRotationRename, 1},
        Case{core::PersistenceOperation::JournalCatalogPreviousCopy, 1},
        Case{core::PersistenceOperation::JournalCatalogBackupSync, 1},
        Case{core::PersistenceOperation::JournalCatalogBackupClose, 1},
        Case{core::PersistenceOperation::JournalCatalogPublishRename, 1},
        Case{core::PersistenceOperation::JournalCatalogDirectorySync, 2},
        Case{core::PersistenceOperation::JournalCatalogDirectoryClose, 2},
    };
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const auto path = path_for("io", index);
        prepare_old_authority(path);
        FailOperation observer(cases[index].operation);
        assert(!JournalSegmentCatalogFile::write(
            path.string(), catalog(2), 2, &observer));
        assert(observer.triggered());
        verify_authority_and_recovery(path, cases[index].expected_generation);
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
