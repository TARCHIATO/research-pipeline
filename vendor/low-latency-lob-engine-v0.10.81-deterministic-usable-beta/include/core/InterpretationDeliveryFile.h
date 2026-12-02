#ifndef CORE_INTERPRETATION_DELIVERY_FILE_H
#define CORE_INTERPRETATION_DELIVERY_FILE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/InterpretationDeliveryCodec.h"
#include "core/InterpretationDeliveryFileObserver.h"

namespace core::interpretation {

struct DeliveryFileLimits final {
    DeliveryRecordCodecLimits record{};
    std::uint64_t maximum_file_bytes = UINT64_C(64) << 30;
    std::size_t maximum_transaction_records = 1'000'002;
};

enum class DeliveryFileScanStatus : std::uint8_t {
    Complete,
    IncompleteTail,
    IncompleteTransaction,
    Corrupt,
    LimitExceeded,
    IoError,
    VisitorRejected,
};

struct DeliveryFileScanResult final {
    DeliveryFileScanStatus status = DeliveryFileScanStatus::IoError;
    DeliveryRecordDecodeError decode_error =
        DeliveryRecordDecodeError::None;
    std::uint64_t file_bytes = 0;
    std::uint64_t committed_bytes = 0;
    std::uint64_t record_count = 0;
    std::uint64_t transaction_count = 0;
    std::optional<lob::domain::SourceIdentity> source;
    std::optional<std::uint64_t> last_kinetic_sequence;

    [[nodiscard]] bool repairable() const noexcept {
        return status == DeliveryFileScanStatus::IncompleteTail ||
               status == DeliveryFileScanStatus::IncompleteTransaction;
    }
};

class InterpretationDeliveryFileScanner final {
public:
    using RecordVisitor =
        std::function<bool(const InterpretationDeliveryRecord&)>;

    // Visitors observe a complete transaction only after its commit record
    // has been validated. Visitor scans acquire a non-blocking shared file
    // lock so a concurrent writer cannot invalidate the second read pass.
    [[nodiscard]] static DeliveryFileScanResult scan(
        const std::string& path, const DeliveryFileLimits& limits = {},
        const RecordVisitor& visitor = {});
};

enum class DeliveryFileSyncMode : std::uint8_t {
    None,
    Data,
    Full,
};

class InterpretationDeliveryFileWriter final {
public:
    explicit InterpretationDeliveryFileWriter(
        std::string path, const DeliveryFileLimits& limits = {},
        DeliveryFileSyncMode sync_mode = DeliveryFileSyncMode::Data,
        bool repair_incomplete_tail = true,
        IInterpretationDeliveryFileObserver* observer = nullptr,
        bool create_if_missing = true);
    ~InterpretationDeliveryFileWriter();

    InterpretationDeliveryFileWriter(
        const InterpretationDeliveryFileWriter&) = delete;
    InterpretationDeliveryFileWriter& operator=(
        const InterpretationDeliveryFileWriter&) = delete;

    [[nodiscard]] bool is_open() const noexcept {
        return fd_ >= 0 && !failed_;
    }
    [[nodiscard]] bool recovered_incomplete_tail() const noexcept {
        return recovered_incomplete_tail_;
    }
    [[nodiscard]] std::uint64_t committed_bytes() const noexcept {
        return committed_bytes_;
    }
    [[nodiscard]] std::uint64_t records_written() const noexcept {
        return records_written_;
    }

    // Transaction records are appended to an uncommitted file tail as they
    // arrive. committed_bytes advances only after semantic validation and
    // synchronization of the matching commit record.
    [[nodiscard]] bool append(const InterpretationDeliveryRecord& record);
    [[nodiscard]] bool abort_transaction(
        std::uint64_t transaction_id = 0) noexcept;
    [[nodiscard]] bool synchronize() noexcept;
    [[nodiscard]] bool transaction_active() const noexcept {
        return transaction_ != Transaction::None;
    }

private:
    enum class Transaction : std::uint8_t { None, Snapshot, Replay };
    struct TransactionState;

    [[nodiscard]] bool append_live(
        const InterpretationDeliveryRecord& record);
    [[nodiscard]] bool begin_transaction(
        const InterpretationDeliveryRecord& record);
    [[nodiscard]] bool append_transaction(
        const InterpretationDeliveryRecord& record);
    [[nodiscard]] bool write_bytes(
        const std::vector<std::uint8_t>& bytes) noexcept;
    [[nodiscard]] bool sync_file(
        DeliveryFileOperation operation,
        DeliveryFileBoundary boundary) noexcept;
    void close_file() noexcept;

    std::string path_;
    DeliveryFileLimits limits_{};
    DeliveryFileSyncMode sync_mode_ = DeliveryFileSyncMode::Data;
    IInterpretationDeliveryFileObserver* observer_ = nullptr;
    int fd_ = -1;
    bool failed_ = false;
    bool recovered_incomplete_tail_ = false;
    std::uint64_t committed_bytes_ = 0;
    std::uint64_t write_offset_ = 0;
    std::uint64_t records_written_ = 0;
    std::optional<lob::domain::SourceIdentity> source_;
    std::optional<std::uint64_t> last_kinetic_sequence_;
    Transaction transaction_ = Transaction::None;
    std::uint64_t transaction_id_ = 0;
    std::size_t transaction_record_count_ = 0;
    std::unique_ptr<TransactionState> transaction_state_;
};

}  // namespace core::interpretation

#endif
