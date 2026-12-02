#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

#include "core/JournalBatchCodec.h"
#include "core/PersistenceBoundaryObserver.h"
#include "utils/Sha256.h"

namespace core::journal {

struct JournalFileLimits final {
    JournalBatchLimits batch{};
    std::uint64_t maximum_file_bytes = UINT64_C(64) << 30;
};

enum class JournalScanStatus : std::uint8_t {
    Complete,
    IncompleteTail,
    Corrupt,
    LimitExceeded,
    IoError,
    VisitorRejected,
};

struct JournalScanResult final {
    JournalScanStatus status = JournalScanStatus::IoError;
    portable::DecodeError decode_error = portable::DecodeError::None;
    std::uint64_t file_bytes = 0;
    std::uint64_t committed_bytes = 0;
    std::uint64_t batch_count = 0;
    std::uint64_t event_count = 0;
    std::optional<std::uint64_t> first_journal_sequence;
    std::optional<std::uint64_t> last_journal_sequence;
    std::optional<lob::domain::SourceIdentity> source;
    lob::utils::Sha256::Digest committed_digest{};
    std::optional<lob::utils::Sha256::Digest> requested_prefix_digest;
    std::optional<std::uint64_t> requested_prefix_last_journal_sequence;

    [[nodiscard]] bool has_complete_prefix() const noexcept {
        return status == JournalScanStatus::Complete ||
               status == JournalScanStatus::IncompleteTail;
    }
};

class JournalFileScanner final {
public:
    using BatchVisitor = std::function<bool(const DecodedJournalBatch&)>;

    [[nodiscard]] static JournalScanResult scan(
        const std::string& path, const JournalFileLimits& limits = {},
        const BatchVisitor& visitor = {},
        std::optional<std::uint64_t> requested_prefix_bytes = std::nullopt);
};

class JournalFileReadLease final {
public:
    explicit JournalFileReadLease(const std::string& path) noexcept;
    ~JournalFileReadLease();

    JournalFileReadLease(const JournalFileReadLease&) = delete;
    JournalFileReadLease& operator=(const JournalFileReadLease&) = delete;
    JournalFileReadLease(JournalFileReadLease&& other) noexcept;
    JournalFileReadLease& operator=(JournalFileReadLease&& other) noexcept;

    [[nodiscard]] bool acquired() const noexcept { return fd_ >= 0; }
    [[nodiscard]] bool same_file(
        const JournalFileReadLease& other) const noexcept;
    [[nodiscard]] JournalScanResult scan(
        const JournalFileLimits& limits = {},
        const JournalFileScanner::BatchVisitor& visitor = {},
        std::optional<std::uint64_t> requested_prefix_bytes =
            std::nullopt) const;

private:
    void close_file() noexcept;

    int fd_ = -1;
    std::uint64_t device_ = 0;
    std::uint64_t inode_ = 0;
};

enum class JournalSyncMode : std::uint8_t {
    None,
    Data,
    Full,
};

class JournalFileWriter final {
public:
    explicit JournalFileWriter(
        std::string path, const JournalFileLimits& limits = {},
        JournalSyncMode sync_mode = JournalSyncMode::Data,
        bool repair_incomplete_tail = true,
        IPersistenceBoundaryObserver* boundary_observer = nullptr);
    ~JournalFileWriter();

    JournalFileWriter(const JournalFileWriter&) = delete;
    JournalFileWriter& operator=(const JournalFileWriter&) = delete;

    [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0 && !failed_; }
    [[nodiscard]] bool recovered_incomplete_tail() const noexcept {
        return recovered_incomplete_tail_;
    }
    [[nodiscard]] std::uint64_t committed_bytes() const noexcept {
        return committed_bytes_;
    }
    [[nodiscard]] std::optional<std::uint64_t> last_journal_sequence() const noexcept {
        return last_journal_sequence_;
    }

    bool append(std::span<const lob::domain::NormalizedEvent> events,
                std::uint64_t first_journal_sequence);

private:
    bool write_all(std::uint64_t offset,
                   std::span<const std::uint8_t> bytes,
                   PersistenceOperation operation) noexcept;
    bool synchronize(
        std::optional<PersistenceOperation> operation = std::nullopt) noexcept;
    void close_file() noexcept;

    std::string path_;
    JournalFileLimits limits_{};
    JournalSyncMode sync_mode_ = JournalSyncMode::Data;
    int fd_ = -1;
    bool failed_ = false;
    bool recovered_incomplete_tail_ = false;
    std::uint64_t committed_bytes_ = 0;
    std::optional<std::uint64_t> last_journal_sequence_;
    std::optional<lob::domain::SourceIdentity> source_;
    IPersistenceBoundaryObserver* boundary_observer_ = nullptr;
};

}  // namespace core::journal
