#include "core/JournalFile.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core::journal {
namespace {

constexpr std::array<std::uint8_t, 8> batch_magic{
    'L', 'O', 'B', 'J', 'N', 'L', '2', 0};

std::uint32_t little_u32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8) |
           (static_cast<std::uint32_t>(bytes[2]) << 16) |
           (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::uint64_t little_u64(const std::uint8_t* bytes) noexcept {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < 8; ++index) {
        value |= static_cast<std::uint64_t>(bytes[index]) << (index * 8);
    }
    return value;
}

#ifndef _WIN32
bool read_all(int fd, std::uint64_t offset,
              std::span<std::uint8_t> bytes) noexcept {
    std::size_t completed = 0;
    while (completed < bytes.size()) {
        const auto result = ::pread(fd, bytes.data() + completed,
            bytes.size() - completed,
            static_cast<off_t>(offset + completed));
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        completed += static_cast<std::size_t>(result);
    }
    return true;
}

bool sync_parent_directory(const std::string& path) noexcept {
    try {
        const auto parent = std::filesystem::path(path).parent_path();
        const std::string directory = parent.empty() ? "." : parent.string();
        const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        const bool synced = ::fsync(fd) == 0;
        const bool closed = ::close(fd) == 0;
        return synced && closed;
    } catch (...) {
        return false;
    }
}
#endif

}  // namespace

namespace {

JournalScanResult scan_fd(
    int fd, const JournalFileLimits& limits,
    const JournalFileScanner::BatchVisitor& visitor,
    std::optional<std::uint64_t> requested_prefix_bytes) {
    JournalScanResult result;
#ifndef _WIN32
    if (fd < 0) return result;
    struct stat state{};
    if (::fstat(fd, &state) != 0 || state.st_size < 0 ||
        !S_ISREG(state.st_mode)) {
        return result;
    }
    result.file_bytes = static_cast<std::uint64_t>(state.st_size);
    if (result.file_bytes > limits.maximum_file_bytes) {
        result.status = JournalScanStatus::LimitExceeded;
        return result;
    }

    lob::utils::Sha256 committed_hash;
    std::uint64_t offset = 0;
    if (requested_prefix_bytes == 0) {
        result.requested_prefix_digest = committed_hash.finish();
    }
    while (offset < result.file_bytes) {
        const std::uint64_t remaining = result.file_bytes - offset;
        if (remaining < JournalBatchCodec::header_size) {
            result.status = JournalScanStatus::IncompleteTail;
            return result;
        }
        std::array<std::uint8_t, JournalBatchCodec::header_size> header{};
        if (!read_all(fd, offset, header)) {
            return result;
        }
        if (!std::equal(batch_magic.begin(), batch_magic.end(), header.begin()) ||
            little_u32(header.data() + 8) != JournalBatchCodec::format_version ||
            little_u32(header.data() + 12) != JournalBatchCodec::header_size) {
            result.status = JournalScanStatus::Corrupt;
            result.decode_error = portable::DecodeError::UnsupportedRecord;
            return result;
        }
        const std::uint64_t frame_bytes = little_u64(header.data() + 16);
        if (frame_bytes < JournalBatchCodec::minimum_batch_size) {
            result.status = JournalScanStatus::Corrupt;
            result.decode_error = portable::DecodeError::InvalidRecord;
            return result;
        }
        if (frame_bytes > limits.batch.maximum_batch_bytes ||
            frame_bytes > std::numeric_limits<std::size_t>::max()) {
            result.status = JournalScanStatus::LimitExceeded;
            result.decode_error = portable::DecodeError::RecordTooLarge;
            return result;
        }
        if (remaining < frame_bytes) {
            result.status = JournalScanStatus::IncompleteTail;
            return result;
        }
        std::vector<std::uint8_t> frame(static_cast<std::size_t>(frame_bytes));
        if (!read_all(fd, offset, frame)) {
            return result;
        }
        auto decoded = JournalBatchCodec::decode_one(frame, limits.batch);
        if (!decoded || decoded.consumed != frame.size()) {
            result.status = JournalScanStatus::Corrupt;
            result.decode_error = decoded.error;
            return result;
        }
        if (result.last_journal_sequence) {
            if (*result.last_journal_sequence ==
                    std::numeric_limits<std::uint64_t>::max() ||
                decoded.batch->first_journal_sequence !=
                    *result.last_journal_sequence + 1 ||
                decoded.batch->source != *result.source) {
                result.status = JournalScanStatus::Corrupt;
                result.decode_error = portable::DecodeError::InvalidRecord;
                return result;
            }
        } else {
            result.first_journal_sequence = decoded.batch->first_journal_sequence;
            result.source = decoded.batch->source;
        }
        result.last_journal_sequence = decoded.batch->last_journal_sequence;
        ++result.batch_count;
        if (decoded.batch->events.size() >
            std::numeric_limits<std::uint64_t>::max() - result.event_count) {
            result.status = JournalScanStatus::LimitExceeded;
            return result;
        }
        result.event_count += decoded.batch->events.size();
        committed_hash.update(frame.data(), frame.size());
        offset += frame_bytes;
        result.committed_bytes = offset;
        if (requested_prefix_bytes == offset) {
            result.requested_prefix_digest = committed_hash.finish();
            result.requested_prefix_last_journal_sequence =
                result.last_journal_sequence;
        }
        if (visitor && !visitor(*decoded.batch)) {
            result.status = JournalScanStatus::VisitorRejected;
            return result;
        }
    }
    result.status = JournalScanStatus::Complete;
    result.committed_digest = committed_hash.finish();
#else
    (void)fd;
    (void)limits;
    (void)visitor;
    (void)requested_prefix_bytes;
#endif
    return result;
}

}  // namespace

JournalScanResult JournalFileScanner::scan(
    const std::string& path, const JournalFileLimits& limits,
    const BatchVisitor& visitor,
    std::optional<std::uint64_t> requested_prefix_bytes) {
#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return {};
    auto result = scan_fd(fd, limits, visitor, requested_prefix_bytes);
    (void)::close(fd);
    return result;
#else
    (void)path;
    (void)limits;
    (void)visitor;
    (void)requested_prefix_bytes;
    return {};
#endif
}

JournalFileReadLease::JournalFileReadLease(
    const std::string& path) noexcept {
#ifndef _WIN32
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    struct stat state{};
    if (fd_ < 0 || ::fstat(fd_, &state) != 0 || state.st_size < 0 ||
        !S_ISREG(state.st_mode) || ::flock(fd_, LOCK_SH | LOCK_NB) != 0) {
        close_file();
        return;
    }
    device_ = static_cast<std::uint64_t>(state.st_dev);
    inode_ = static_cast<std::uint64_t>(state.st_ino);
#else
    (void)path;
#endif
}

JournalFileReadLease::~JournalFileReadLease() {
    close_file();
}

JournalFileReadLease::JournalFileReadLease(
    JournalFileReadLease&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)),
      device_(std::exchange(other.device_, 0)),
      inode_(std::exchange(other.inode_, 0)) {}

JournalFileReadLease& JournalFileReadLease::operator=(
    JournalFileReadLease&& other) noexcept {
    if (this == &other) return *this;
    close_file();
    fd_ = std::exchange(other.fd_, -1);
    device_ = std::exchange(other.device_, 0);
    inode_ = std::exchange(other.inode_, 0);
    return *this;
}

bool JournalFileReadLease::same_file(
    const JournalFileReadLease& other) const noexcept {
    return acquired() && other.acquired() && device_ == other.device_ &&
           inode_ == other.inode_;
}

JournalScanResult JournalFileReadLease::scan(
    const JournalFileLimits& limits,
    const JournalFileScanner::BatchVisitor& visitor,
    std::optional<std::uint64_t> requested_prefix_bytes) const {
    return scan_fd(fd_, limits, visitor, requested_prefix_bytes);
}

void JournalFileReadLease::close_file() noexcept {
#ifndef _WIN32
    if (fd_ >= 0) {
        (void)::flock(fd_, LOCK_UN);
        (void)::close(fd_);
        fd_ = -1;
    }
#endif
    device_ = 0;
    inode_ = 0;
}

JournalFileWriter::JournalFileWriter(
    std::string path, const JournalFileLimits& limits,
    JournalSyncMode sync_mode, bool repair_incomplete_tail,
    IPersistenceBoundaryObserver* boundary_observer)
    : path_(std::move(path)), limits_(limits), sync_mode_(sync_mode),
      boundary_observer_(boundary_observer) {
#ifndef _WIN32
    const bool existed = ::access(path_.c_str(), F_OK) == 0;
    fd_ = ::open(path_.c_str(),
                 O_RDWR | O_CREAT | O_CLOEXEC | O_NONBLOCK, 0644);
    struct stat state{};
    if (fd_ < 0 || ::fstat(fd_, &state) != 0 || !S_ISREG(state.st_mode) ||
        limits_.maximum_file_bytes >
            static_cast<std::uint64_t>(
                std::numeric_limits<off_t>::max()) ||
        ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
        close_file();
        return;
    }
    if (!existed && sync_mode_ != JournalSyncMode::None &&
        (!synchronize() || !sync_parent_directory(path_))) {
        close_file();
        return;
    }
    const auto scan = JournalFileScanner::scan(path_, limits_);
    if (scan.status == JournalScanStatus::IncompleteTail &&
        repair_incomplete_tail) {
        if (::ftruncate(fd_, static_cast<off_t>(scan.committed_bytes)) != 0 ||
            ::fsync(fd_) != 0) {
            close_file();
            return;
        }
        recovered_incomplete_tail_ = true;
    } else if (scan.status != JournalScanStatus::Complete) {
        close_file();
        return;
    }
    committed_bytes_ = scan.committed_bytes;
    last_journal_sequence_ = scan.last_journal_sequence;
    source_ = scan.source;
#else
    (void)repair_incomplete_tail;
#endif
}

JournalFileWriter::~JournalFileWriter() {
    close_file();
}

bool JournalFileWriter::write_all(
    std::uint64_t offset, std::span<const std::uint8_t> bytes,
    PersistenceOperation operation) noexcept {
#ifndef _WIN32
    if (boundary_observer_ != nullptr &&
        boundary_observer_->fail(operation)) return false;
    std::size_t completed = 0;
    while (completed < bytes.size()) {
        const auto result = ::pwrite(fd_, bytes.data() + completed,
            bytes.size() - completed,
            static_cast<off_t>(offset + completed));
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) return false;
        completed += static_cast<std::size_t>(result);
    }
    return true;
#else
    (void)offset;
    (void)bytes;
    (void)operation;
    return false;
#endif
}

bool JournalFileWriter::synchronize(
    std::optional<PersistenceOperation> operation) noexcept {
#ifndef _WIN32
    if (operation && boundary_observer_ != nullptr &&
        boundary_observer_->fail(*operation)) return false;
    if (sync_mode_ == JournalSyncMode::None) return true;
    if (sync_mode_ == JournalSyncMode::Data) {
#ifdef __APPLE__
        return ::fsync(fd_) == 0;
#else
    (void)operation;
        return ::fdatasync(fd_) == 0;
#endif
    }
#ifdef __APPLE__
    return ::fcntl(fd_, F_FULLFSYNC) == 0;
#else
    return ::fsync(fd_) == 0;
#endif
#else
    return false;
#endif
}

bool JournalFileWriter::append(
    std::span<const lob::domain::NormalizedEvent> events,
    std::uint64_t first_journal_sequence) {
    if (!is_open() || events.empty()) return false;
    if (last_journal_sequence_ &&
        (*last_journal_sequence_ == std::numeric_limits<std::uint64_t>::max() ||
         first_journal_sequence != *last_journal_sequence_ + 1)) return false;
    if (source_ && events.front().context.source != *source_) return false;
    auto frame = JournalBatchCodec::encode(
        events, first_journal_sequence, limits_.batch);
    if (!frame || frame->size() < 8 ||
        frame->size() > limits_.maximum_file_bytes ||
        committed_bytes_ > limits_.maximum_file_bytes - frame->size()) return false;

    constexpr std::size_t marker_bytes = 8;
    const auto body = std::span<const std::uint8_t>{*frame}.first(
        frame->size() - marker_bytes);
    const auto marker = std::span<const std::uint8_t>{*frame}.last(marker_bytes);
    if (!write_all(committed_bytes_, body,
                   PersistenceOperation::JournalBodyWrite)) {
        failed_ = true;
        return false;
    }
    if (boundary_observer_ != nullptr)
        boundary_observer_->reached(PersistenceBoundary::JournalBodyWritten);
    if (!synchronize(PersistenceOperation::JournalBodySync)) {
        failed_ = true;
        return false;
    }
    if (boundary_observer_ != nullptr)
        boundary_observer_->reached(PersistenceBoundary::JournalBodySynced);
    if (!write_all(committed_bytes_ + body.size(), marker,
                   PersistenceOperation::JournalCommitMarkerWrite)) {
        failed_ = true;
        return false;
    }
    if (boundary_observer_ != nullptr)
        boundary_observer_->reached(
            PersistenceBoundary::JournalCommitMarkerWritten);
    if (!synchronize(PersistenceOperation::JournalCommitMarkerSync)) {
        failed_ = true;
        return false;
    }
    if (boundary_observer_ != nullptr)
        boundary_observer_->reached(
            PersistenceBoundary::JournalCommitMarkerSynced);
    committed_bytes_ += frame->size();
    last_journal_sequence_ = first_journal_sequence + events.size() - 1;
    if (!source_) source_ = events.front().context.source;
    return true;
}

void JournalFileWriter::close_file() noexcept {
#ifndef _WIN32
    if (fd_ >= 0) {
        (void)::flock(fd_, LOCK_UN);
        (void)::close(fd_);
        fd_ = -1;
    }
#endif
}

}  // namespace core::journal
