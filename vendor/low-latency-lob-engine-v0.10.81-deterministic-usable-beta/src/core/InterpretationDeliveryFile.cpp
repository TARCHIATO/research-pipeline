#include "core/InterpretationDeliveryFile.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <new>
#include <stdexcept>
#include <unordered_set>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::interpretation {
namespace {

std::uint32_t little_u32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

lob::domain::SourceIdentity source_of(
    const InterpretationEvent& event) noexcept {
    return {event.feed_id, event.channel_id, event.session_id,
            event.trading_day};
}

bool next_sequence(std::optional<std::uint64_t> previous,
                   std::uint64_t candidate) noexcept {
    if (candidate == 0) return false;
    if (!previous) return true;
    return *previous != std::numeric_limits<std::uint64_t>::max() &&
           candidate == *previous + 1;
}

bool valid_live(const InterpretationDeliveryRecord& record,
                const std::optional<lob::domain::SourceIdentity>& source,
                std::optional<std::uint64_t> last_sequence) noexcept {
    return record.type == DeliveryRecordType::LiveEvent &&
           (!source || source_of(record.event) == *source) &&
           next_sequence(last_sequence, record.event.kinetic_sequence);
}

struct ScanTransaction final {
    enum class Kind : std::uint8_t { None, Snapshot, Replay };

    Kind kind = Kind::None;
    std::uint64_t id = 0;
    std::uint64_t start_offset = 0;
    std::size_t record_count = 0;
    std::size_t expected_records = 0;
    InterpretationSnapshotHeader snapshot{};
    InterpretationControlResponse replay{};
    std::unordered_set<std::uint32_t> instruments;
    std::unordered_set<std::uint64_t> orders;
    std::size_t observed_instruments = 0;
    std::uint64_t observed_orders = 0;
    std::uint64_t observed_replay_events = 0;
    bool orders_started = false;

    [[nodiscard]] bool active() const noexcept { return kind != Kind::None; }

    void reset() {
        kind = Kind::None;
        id = 0;
        start_offset = 0;
        record_count = 0;
        expected_records = 0;
        snapshot = {};
        replay = {};
        instruments.clear();
        orders.clear();
        observed_instruments = 0;
        observed_orders = 0;
        observed_replay_events = 0;
        orders_started = false;
    }

    [[nodiscard]] bool begin(
        const InterpretationDeliveryRecord& record, std::uint64_t offset,
        const DeliveryFileLimits& limits,
        const std::optional<lob::domain::SourceIdentity>& current_source,
        std::optional<std::uint64_t> current_sequence) {
        if (active() || record.transaction_id == 0) return false;
        reset();
        id = record.transaction_id;
        start_offset = offset;
        record_count = 1;
        if (record.type == DeliveryRecordType::SnapshotBegin) {
            const auto& header = record.snapshot_header;
            const auto instrument_count = static_cast<std::uint64_t>(
                header.instrument_count);
            if ((header.validity != lob::domain::StateValidity::Valid &&
                 header.validity != lob::domain::StateValidity::Closed) ||
                header.active_order_count >
                    std::numeric_limits<std::uint64_t>::max() -
                        instrument_count - 2 ||
                instrument_count + header.active_order_count + 2 >
                    limits.maximum_transaction_records ||
                (current_source && *current_source == header.source &&
                 current_sequence &&
                 header.last_kinetic_sequence < *current_sequence))
                return false;
            kind = Kind::Snapshot;
            snapshot = header;
            expected_records = static_cast<std::size_t>(
                instrument_count + header.active_order_count + 2);
            instruments.reserve(std::min<std::size_t>(
                header.instrument_count, 65'536));
            orders.reserve(static_cast<std::size_t>(
                std::min<std::uint64_t>(
                    header.active_order_count, 65'536)));
            return true;
        }
        if (record.type != DeliveryRecordType::ReplayBegin ||
            !current_source) return false;
        const auto& header = record.replay_header;
        if (header.status != ControlResponseStatus::ReplayAvailable ||
            header.replay_frame_count >
                limits.maximum_transaction_records - 2)
            return false;
        if (header.replay_frame_count == 0) {
            if (header.replay_first_sequence != 0 ||
                header.replay_last_sequence != 0) return false;
        } else if (!next_sequence(current_sequence,
                                  header.replay_first_sequence) ||
                   header.replay_last_sequence <
                       header.replay_first_sequence ||
                   header.replay_frame_count !=
                       header.replay_last_sequence -
                           header.replay_first_sequence + 1) {
            return false;
        }
        kind = Kind::Replay;
        replay = header;
        expected_records = static_cast<std::size_t>(
            header.replay_frame_count + 2);
        return true;
    }

    [[nodiscard]] bool append(
        const InterpretationDeliveryRecord& record,
        const std::optional<lob::domain::SourceIdentity>& current_source,
        bool& committed, lob::domain::SourceIdentity& committed_source,
        std::optional<std::uint64_t>& committed_sequence) {
        committed = false;
        if (!active() || record.transaction_id != id ||
            record_count >= expected_records) return false;
        if (kind == Kind::Snapshot) {
            if (record.type == DeliveryRecordType::SnapshotInstrument) {
                if (orders_started ||
                    observed_instruments >= snapshot.instrument_count ||
                    !instruments.insert(
                        record.instrument.instrument_id).second)
                    return false;
                ++observed_instruments;
            } else if (record.type == DeliveryRecordType::SnapshotOrder) {
                orders_started = true;
                if (observed_orders >= snapshot.active_order_count ||
                    !orders.insert(record.order.order_id).second)
                    return false;
                ++observed_orders;
            } else if (record.type == DeliveryRecordType::SnapshotCommit) {
                if (record_count + 1 != expected_records ||
                    observed_instruments != snapshot.instrument_count ||
                    observed_orders != snapshot.active_order_count)
                    return false;
                committed = true;
                committed_source = snapshot.source;
                committed_sequence = snapshot.last_kinetic_sequence;
            } else {
                return false;
            }
        } else if (record.type == DeliveryRecordType::ReplayEvent) {
            if (!current_source || source_of(record.event) != *current_source ||
                observed_replay_events >= replay.replay_frame_count ||
                record.event.kinetic_sequence !=
                    replay.replay_first_sequence + observed_replay_events)
                return false;
            ++observed_replay_events;
        } else if (record.type == DeliveryRecordType::ReplayCommit) {
            if (!current_source || record_count + 1 != expected_records ||
                observed_replay_events != replay.replay_frame_count)
                return false;
            committed = true;
            committed_source = *current_source;
            committed_sequence = replay.replay_frame_count == 0
                ? committed_sequence
                : std::optional<std::uint64_t>(replay.replay_last_sequence);
        } else {
            return false;
        }
        ++record_count;
        return true;
    }
};

#ifndef _WIN32
bool read_all(int fd, std::uint64_t offset,
              std::span<std::uint8_t> bytes) noexcept {
    std::size_t completed = 0;
    while (completed < bytes.size()) {
        const auto result = ::pread(
            fd, bytes.data() + completed, bytes.size() - completed,
            static_cast<off_t>(offset + completed));
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        completed += static_cast<std::size_t>(result);
    }
    return true;
}

bool sync_parent_directory(
    const std::string& path,
    IInterpretationDeliveryFileObserver* observer) noexcept {
    try {
        if (observer && observer->fail(
                DeliveryFileOperation::ParentDirectorySync)) return false;
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        const bool synced = ::fsync(fd) == 0;
        const bool closed = ::close(fd) == 0;
        if (synced && closed && observer)
            observer->reached(DeliveryFileBoundary::ParentDirectorySynced);
        return synced && closed;
    } catch (...) {
        return false;
    }
}
#endif

DeliveryFileScanResult scan_fd(
    int fd, const DeliveryFileLimits& limits,
    const InterpretationDeliveryFileScanner::RecordVisitor& visitor) {
    DeliveryFileScanResult result;
#ifndef _WIN32
    try {
        struct stat state{};
        if (fd < 0 || ::fstat(fd, &state) != 0 || state.st_size < 0 ||
            !S_ISREG(state.st_mode)) return result;
        result.file_bytes = static_cast<std::uint64_t>(state.st_size);
        if (result.file_bytes > limits.maximum_file_bytes ||
            limits.maximum_transaction_records < 2) {
            result.status = DeliveryFileScanStatus::LimitExceeded;
            return result;
        }

        auto visit_range = [&](std::uint64_t begin,
                               std::uint64_t end) -> bool {
            auto cursor = begin;
            while (cursor < end) {
                std::array<std::uint8_t,
                    InterpretationDeliveryRecordCodec::header_size> header{};
                if (end - cursor < header.size() ||
                    !read_all(fd, cursor, header)) {
                    result.status = DeliveryFileScanStatus::IoError;
                    return false;
                }
                const auto size = little_u32(header.data() + 12);
                if (size < InterpretationDeliveryRecordCodec::
                               minimum_record_size ||
                    size > limits.record.maximum_record_bytes ||
                    size > end - cursor) {
                    result.status = DeliveryFileScanStatus::Corrupt;
                    return false;
                }
                std::vector<std::uint8_t> bytes(size);
                if (!read_all(fd, cursor, bytes)) {
                    result.status = DeliveryFileScanStatus::IoError;
                    return false;
                }
                const auto decoded =
                    InterpretationDeliveryRecordCodec::decode_one(
                        bytes, limits.record);
                if (!decoded || decoded.consumed != bytes.size()) {
                    result.status = DeliveryFileScanStatus::Corrupt;
                    result.decode_error = decoded.error;
                    return false;
                }
                if (!visitor(*decoded.record)) {
                    result.status = DeliveryFileScanStatus::VisitorRejected;
                    return false;
                }
                cursor += size;
            }
            return cursor == end;
        };

        std::uint64_t offset = 0;
        ScanTransaction transaction;
        while (offset < result.file_bytes) {
            const auto remaining = result.file_bytes - offset;
            if (remaining < InterpretationDeliveryRecordCodec::header_size) {
                result.status = DeliveryFileScanStatus::IncompleteTail;
                return result;
            }
            std::array<std::uint8_t,
                       InterpretationDeliveryRecordCodec::header_size> header{};
            if (!read_all(fd, offset, header)) return result;
            const auto record_bytes = little_u32(header.data() + 12);
            if (record_bytes <
                InterpretationDeliveryRecordCodec::minimum_record_size) {
                result.status = DeliveryFileScanStatus::Corrupt;
                result.decode_error = DeliveryRecordDecodeError::InvalidHeader;
                return result;
            }
            if (record_bytes > limits.record.maximum_record_bytes) {
                result.status = DeliveryFileScanStatus::LimitExceeded;
                result.decode_error = DeliveryRecordDecodeError::RecordTooLarge;
                return result;
            }
            if (remaining < record_bytes) {
                result.status = DeliveryFileScanStatus::IncompleteTail;
                return result;
            }
            std::vector<std::uint8_t> bytes(record_bytes);
            if (!read_all(fd, offset, bytes)) return result;
            const auto decoded = InterpretationDeliveryRecordCodec::decode_one(
                bytes, limits.record);
            if (!decoded || decoded.consumed != bytes.size()) {
                result.status = DeliveryFileScanStatus::Corrupt;
                result.decode_error = decoded.error;
                return result;
            }
            const auto& record = *decoded.record;
            if (!transaction.active()) {
                if (record.type == DeliveryRecordType::LiveEvent) {
                    if (!valid_live(record, result.source,
                                    result.last_kinetic_sequence)) {
                        result.status = DeliveryFileScanStatus::Corrupt;
                        return result;
                    }
                    if (visitor && !visitor(record)) {
                        result.status = DeliveryFileScanStatus::VisitorRejected;
                        return result;
                    }
                    result.source = source_of(record.event);
                    result.last_kinetic_sequence =
                        record.event.kinetic_sequence;
                    ++result.record_count;
                    result.committed_bytes = offset + record_bytes;
                } else if (!transaction.begin(
                               record, offset, limits, result.source,
                               result.last_kinetic_sequence)) {
                    result.status = DeliveryFileScanStatus::Corrupt;
                    return result;
                }
            } else {
                if (transaction.record_count >=
                    limits.maximum_transaction_records) {
                    result.status = DeliveryFileScanStatus::LimitExceeded;
                    return result;
                }
                bool committed = false;
                lob::domain::SourceIdentity committed_source{};
                auto committed_sequence = result.last_kinetic_sequence;
                if (!transaction.append(
                        record, result.source, committed, committed_source,
                        committed_sequence)) {
                    result.status = DeliveryFileScanStatus::Corrupt;
                    return result;
                }
                if (committed) {
                    const auto transaction_end = offset + record_bytes;
                    if (visitor && !visit_range(
                            transaction.start_offset, transaction_end))
                        return result;
                    result.source = committed_source;
                    result.last_kinetic_sequence = committed_sequence;
                    result.record_count += transaction.record_count;
                    ++result.transaction_count;
                    result.committed_bytes = transaction_end;
                    transaction.reset();
                }
            }
            offset += record_bytes;
        }
        result.status = transaction.active()
            ? DeliveryFileScanStatus::IncompleteTransaction
            : DeliveryFileScanStatus::Complete;
    } catch (const std::bad_alloc&) {
        result.status = DeliveryFileScanStatus::LimitExceeded;
    } catch (const std::length_error&) {
        result.status = DeliveryFileScanStatus::LimitExceeded;
    }
#else
    (void)fd;
    (void)limits;
    (void)visitor;
#endif
    return result;
}

}  // namespace

struct InterpretationDeliveryFileWriter::TransactionState final {
    InterpretationSnapshotHeader snapshot{};
    InterpretationControlResponse replay{};
    std::unordered_set<std::uint32_t> instruments;
    std::unordered_set<std::uint64_t> orders;
    std::uint64_t observed_orders = 0;
    std::uint64_t next_replay_sequence = 0;
    std::size_t observed_instruments = 0;
    bool orders_started = false;

    void reset() {
        snapshot = {};
        replay = {};
        instruments.clear();
        orders.clear();
        observed_orders = 0;
        next_replay_sequence = 0;
        observed_instruments = 0;
        orders_started = false;
    }
};

DeliveryFileScanResult InterpretationDeliveryFileScanner::scan(
    const std::string& path, const DeliveryFileLimits& limits,
    const RecordVisitor& visitor) {
#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    if (visitor && ::flock(fd, LOCK_SH | LOCK_NB) != 0) {
        (void)::close(fd);
        return {};
    }
    auto result = scan_fd(fd, limits, visitor);
    if (visitor) (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return result;
#else
    (void)path;
    (void)limits;
    (void)visitor;
    return {};
#endif
}

InterpretationDeliveryFileWriter::InterpretationDeliveryFileWriter(
    std::string path, const DeliveryFileLimits& limits,
    DeliveryFileSyncMode sync_mode, bool repair_incomplete_tail,
    IInterpretationDeliveryFileObserver* observer, bool create_if_missing)
    : path_(std::move(path)), limits_(limits), sync_mode_(sync_mode),
      observer_(observer) {
    if (path_.empty() || limits_.maximum_file_bytes <
            InterpretationDeliveryRecordCodec::minimum_record_size ||
        limits_.maximum_transaction_records < 2) return;
    try {
        transaction_state_ = std::make_unique<TransactionState>();
    } catch (...) {
        return;
    }
#ifndef _WIN32
    const bool existed = ::access(path_.c_str(), F_OK) == 0;
    if (!existed && !create_if_missing) return;
    int open_flags = O_RDWR | O_CLOEXEC | O_NONBLOCK;
    if (create_if_missing) open_flags |= O_CREAT;
#ifdef O_NOFOLLOW
    open_flags |= O_NOFOLLOW;
#endif
    fd_ = ::open(path_.c_str(), open_flags, 0600);
    struct stat state{};
    if (fd_ < 0 || ::fstat(fd_, &state) != 0 || !S_ISREG(state.st_mode) ||
        limits_.maximum_file_bytes > static_cast<std::uint64_t>(
            std::numeric_limits<off_t>::max()) ||
        ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
        close_file();
        return;
    }
    if (!existed && sync_mode_ != DeliveryFileSyncMode::None &&
        (!sync_file(DeliveryFileOperation::FileCreateSync,
                    DeliveryFileBoundary::FileCreated) ||
         !sync_parent_directory(path_, observer_))) {
        close_file();
        return;
    }
    const auto scan = scan_fd(fd_, limits_, {});
    if (scan.repairable() && repair_incomplete_tail) {
        if ((observer_ && observer_->fail(
                 DeliveryFileOperation::RepairTruncate)) ||
            ::ftruncate(fd_, static_cast<off_t>(scan.committed_bytes)) != 0) {
            close_file();
            return;
        }
        if (observer_)
            observer_->reached(DeliveryFileBoundary::TailRepairTruncated);
        if ((observer_ && observer_->fail(
                 DeliveryFileOperation::RepairSync)) ||
            ::fsync(fd_) != 0) {
            close_file();
            return;
        }
        if (observer_)
            observer_->reached(DeliveryFileBoundary::TailRepaired);
        recovered_incomplete_tail_ = true;
    } else if (scan.status != DeliveryFileScanStatus::Complete) {
        close_file();
        return;
    }
    committed_bytes_ = scan.committed_bytes;
    write_offset_ = committed_bytes_;
    records_written_ = scan.record_count;
    source_ = scan.source;
    last_kinetic_sequence_ = scan.last_kinetic_sequence;
#else
    (void)repair_incomplete_tail;
#endif
}

InterpretationDeliveryFileWriter::~InterpretationDeliveryFileWriter() {
    close_file();
}

bool InterpretationDeliveryFileWriter::write_bytes(
    const std::vector<std::uint8_t>& bytes) noexcept {
#ifndef _WIN32
    if (observer_ && observer_->fail(DeliveryFileOperation::RecordWrite))
        return false;
    std::size_t completed = 0;
    while (completed < bytes.size()) {
        const auto written = ::pwrite(
            fd_, bytes.data() + completed, bytes.size() - completed,
            static_cast<off_t>(write_offset_ + completed));
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        completed += static_cast<std::size_t>(written);
    }
    if (observer_)
        observer_->reached(DeliveryFileBoundary::RecordWritten);
    return true;
#else
    (void)bytes;
    return false;
#endif
}

bool InterpretationDeliveryFileWriter::sync_file(
    DeliveryFileOperation operation,
    DeliveryFileBoundary boundary) noexcept {
#ifndef _WIN32
    if (sync_mode_ == DeliveryFileSyncMode::None) {
        if (observer_) observer_->reached(boundary);
        return true;
    }
    if (observer_ && observer_->fail(operation)) return false;
    bool synced = false;
    if (sync_mode_ == DeliveryFileSyncMode::Data) {
#ifdef __APPLE__
        synced = ::fsync(fd_) == 0;
#else
        synced = ::fdatasync(fd_) == 0;
#endif
    } else {
#ifdef __APPLE__
        synced = ::fcntl(fd_, F_FULLFSYNC) == 0;
#else
        synced = ::fsync(fd_) == 0;
#endif
    }
    if (synced && observer_) observer_->reached(boundary);
    return synced;
#else
    (void)operation;
    (void)boundary;
    return false;
#endif
}

bool InterpretationDeliveryFileWriter::synchronize() noexcept {
    if (!is_open() || transaction_active() ||
        !sync_file(DeliveryFileOperation::FinalSync,
                   DeliveryFileBoundary::FinalSynchronized)) {
        failed_ = true;
        return false;
    }
    return true;
}

bool InterpretationDeliveryFileWriter::append_live(
    const InterpretationDeliveryRecord& record) {
    if (!valid_live(record, source_, last_kinetic_sequence_)) return false;
    const auto encoded = InterpretationDeliveryRecordCodec::encode(
        record, limits_.record);
    if (!encoded || encoded->size() > limits_.maximum_file_bytes ||
        committed_bytes_ > limits_.maximum_file_bytes - encoded->size())
        return false;
    if (!write_bytes(*encoded) ||
        !sync_file(DeliveryFileOperation::LiveCommitSync,
                   DeliveryFileBoundary::LiveCommitted)) {
        failed_ = true;
        return false;
    }
    committed_bytes_ += encoded->size();
    write_offset_ = committed_bytes_;
    ++records_written_;
    source_ = source_of(record.event);
    last_kinetic_sequence_ = record.event.kinetic_sequence;
    return true;
}

bool InterpretationDeliveryFileWriter::begin_transaction(
    const InterpretationDeliveryRecord& record) {
    if (record.transaction_id == 0 || !transaction_state_) return false;
    const bool snapshot = record.type == DeliveryRecordType::SnapshotBegin;
    if (!snapshot && record.type != DeliveryRecordType::ReplayBegin)
        return false;
    auto& state = *transaction_state_;
    state.reset();
    if (snapshot) {
        const auto& header = record.snapshot_header;
        const auto instruments = static_cast<std::uint64_t>(
            header.instrument_count);
        if ((header.validity != lob::domain::StateValidity::Valid &&
             header.validity != lob::domain::StateValidity::Closed) ||
            header.active_order_count >
                std::numeric_limits<std::uint64_t>::max() - instruments - 2 ||
            instruments + header.active_order_count + 2 >
                limits_.maximum_transaction_records ||
            (source_ && *source_ == header.source &&
             last_kinetic_sequence_ &&
             header.last_kinetic_sequence < *last_kinetic_sequence_))
            return false;
        state.snapshot = header;
        state.instruments.reserve(std::min<std::size_t>(
            header.instrument_count, 65'536));
        state.orders.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(
            header.active_order_count, 65'536)));
    } else {
        const auto& header = record.replay_header;
        if (!source_ ||
            header.status != ControlResponseStatus::ReplayAvailable ||
            header.replay_frame_count >
                limits_.maximum_transaction_records - 2)
            return false;
        if (header.replay_frame_count == 0) {
            if (header.replay_first_sequence != 0 ||
                header.replay_last_sequence != 0) return false;
        } else if (!next_sequence(last_kinetic_sequence_,
                                  header.replay_first_sequence) ||
                   header.replay_last_sequence <
                       header.replay_first_sequence ||
                   header.replay_frame_count !=
                       header.replay_last_sequence -
                           header.replay_first_sequence + 1) {
            return false;
        }
        state.replay = header;
        state.next_replay_sequence = header.replay_first_sequence;
    }
    const auto encoded = InterpretationDeliveryRecordCodec::encode(
        record, limits_.record);
    if (!encoded || encoded->size() > limits_.maximum_file_bytes ||
        write_offset_ > limits_.maximum_file_bytes - encoded->size() ||
        !write_bytes(*encoded)) {
        failed_ = true;
        return false;
    }
    write_offset_ += encoded->size();
    transaction_ = snapshot ? Transaction::Snapshot : Transaction::Replay;
    transaction_id_ = record.transaction_id;
    transaction_record_count_ = 1;
    return true;
}

bool InterpretationDeliveryFileWriter::append_transaction(
    const InterpretationDeliveryRecord& record) {
    if (!transaction_state_ || record.transaction_id != transaction_id_ ||
        transaction_record_count_ >= limits_.maximum_transaction_records)
        return false;
    auto& state = *transaction_state_;
    bool commit = false;
    if (transaction_ == Transaction::Snapshot) {
        if (record.type == DeliveryRecordType::SnapshotInstrument) {
            if (state.orders_started ||
                state.observed_instruments >=
                    state.snapshot.instrument_count ||
                !state.instruments.insert(
                    record.instrument.instrument_id).second)
                return false;
            ++state.observed_instruments;
        } else if (record.type == DeliveryRecordType::SnapshotOrder) {
            state.orders_started = true;
            if (state.observed_orders >= state.snapshot.active_order_count ||
                !state.orders.insert(record.order.order_id).second)
                return false;
            ++state.observed_orders;
        } else if (record.type == DeliveryRecordType::SnapshotCommit) {
            commit = state.observed_instruments ==
                         state.snapshot.instrument_count &&
                     state.observed_orders ==
                         state.snapshot.active_order_count;
            if (!commit) return false;
        } else {
            return false;
        }
    } else {
        if (record.type == DeliveryRecordType::ReplayEvent) {
            if (!source_ || source_of(record.event) != *source_ ||
                state.next_replay_sequence == 0 ||
                record.event.kinetic_sequence !=
                    state.next_replay_sequence ||
                state.next_replay_sequence >
                    state.replay.replay_last_sequence)
                return false;
            ++state.next_replay_sequence;
        } else if (record.type == DeliveryRecordType::ReplayCommit) {
            const auto observed = transaction_record_count_ - 1;
            commit = observed == state.replay.replay_frame_count &&
                (observed == 0 || state.next_replay_sequence ==
                    state.replay.replay_last_sequence + 1);
            if (!commit) return false;
        } else {
            return false;
        }
    }
    const auto encoded = InterpretationDeliveryRecordCodec::encode(
        record, limits_.record);
    if (!encoded || encoded->size() > limits_.maximum_file_bytes ||
        write_offset_ > limits_.maximum_file_bytes - encoded->size() ||
        !write_bytes(*encoded)) {
        failed_ = true;
        return false;
    }
    write_offset_ += encoded->size();
    ++transaction_record_count_;
    if (!commit) return true;
    if (!sync_file(DeliveryFileOperation::TransactionCommitSync,
                   DeliveryFileBoundary::TransactionCommitted)) {
        failed_ = true;
        return false;
    }
    committed_bytes_ = write_offset_;
    records_written_ += transaction_record_count_;
    if (transaction_ == Transaction::Snapshot) {
        source_ = state.snapshot.source;
        last_kinetic_sequence_ = state.snapshot.last_kinetic_sequence;
    } else if (state.replay.replay_frame_count != 0) {
        last_kinetic_sequence_ = state.replay.replay_last_sequence;
    }
    transaction_ = Transaction::None;
    transaction_id_ = 0;
    transaction_record_count_ = 0;
    state.reset();
    return true;
}

bool InterpretationDeliveryFileWriter::append(
    const InterpretationDeliveryRecord& record) {
    try {
        if (!is_open()) return false;
        if (transaction_ == Transaction::None) {
            if (record.type == DeliveryRecordType::LiveEvent)
                return append_live(record);
            return begin_transaction(record);
        }
        return append_transaction(record);
    } catch (const std::bad_alloc&) {
        failed_ = true;
        return false;
    } catch (const std::length_error&) {
        failed_ = true;
        return false;
    }
}

bool InterpretationDeliveryFileWriter::abort_transaction(
    std::uint64_t transaction_id) noexcept {
    if (!is_open() || !transaction_active() ||
        (transaction_id != 0 && transaction_id != transaction_id_))
        return false;
#ifndef _WIN32
    if ((observer_ && observer_->fail(
             DeliveryFileOperation::AbortTruncate)) ||
        ::ftruncate(fd_, static_cast<off_t>(committed_bytes_)) != 0) {
        failed_ = true;
        return false;
    }
    if (observer_)
        observer_->reached(DeliveryFileBoundary::TransactionTruncated);
    if (!sync_file(DeliveryFileOperation::AbortSync,
                   DeliveryFileBoundary::TransactionAborted)) {
        failed_ = true;
        return false;
    }
    write_offset_ = committed_bytes_;
    transaction_ = Transaction::None;
    transaction_id_ = 0;
    transaction_record_count_ = 0;
    if (transaction_state_) transaction_state_->reset();
    return true;
#else
    (void)transaction_id;
    failed_ = true;
    return false;
#endif
}

void InterpretationDeliveryFileWriter::close_file() noexcept {
#ifndef _WIN32
    if (fd_ >= 0) {
        (void)::flock(fd_, LOCK_UN);
        (void)::close(fd_);
        fd_ = -1;
    }
#endif
}

}  // namespace core::interpretation
