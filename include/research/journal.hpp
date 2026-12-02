#pragma once
#include "research/session.hpp"
#include <filesystem>
#include <memory>
#include <stdexcept>
namespace research {
enum class JournalFailure { io, locked, corrupt, incompatible, truncated, poisoned };
class JournalError final : public std::runtime_error {
    JournalFailure failure_;

  public:
    JournalError(JournalFailure failure, const std::string& message)
        : std::runtime_error(message), failure_(failure) {}
    [[nodiscard]] JournalFailure failure() const noexcept {
        return failure_;
    }
};
enum class TailPolicy { reject, truncate_incomplete };
struct RecoveryInfo final {
    std::uint64_t events{}, verified_bytes{}, truncated_bytes{};
};
struct DurableOutcome final {
    EventOutcome outcome{};
    bool committed{};
};
// Single writer, OS file lock. Persistence stays outside the allocation-free
// decision path. Never memcpy a C++ object to disk.
class DurableSession final {
    int fd_{-1};
    std::unique_ptr<SessionEngine> engine_;
    std::uint64_t offset_{}, chain_{};
    RecoveryInfo recovery_{};
    bool poisoned_{};
    DurableSession(const std::filesystem::path&, const PipelineConfig*, TailPolicy);
    void create_header(const PipelineConfig&);
    void recover(TailPolicy);

  public:
    ~DurableSession();
    DurableSession(const DurableSession&) = delete;
    DurableSession& operator=(const DurableSession&) = delete;
    [[nodiscard]] static std::unique_ptr<DurableSession> create(const std::filesystem::path&,
                                                                const PipelineConfig&);
    [[nodiscard]] static std::unique_ptr<DurableSession> open(const std::filesystem::path&,
                                                              TailPolicy = TailPolicy::reject);
    [[nodiscard]] DurableOutcome append(const Event&);
    // Streaming access to an already verified journal under this writer lock.
    // cursor=0 starts after the header; unavailable marks committed EOF.
    [[nodiscard]] Result<Event> read_event(std::uint64_t& cursor) const;
    [[nodiscard]] const SessionEngine& engine() const noexcept {
        return *engine_;
    }
    [[nodiscard]] const RecoveryInfo& recovery() const noexcept {
        return recovery_;
    }
};
} // namespace research
