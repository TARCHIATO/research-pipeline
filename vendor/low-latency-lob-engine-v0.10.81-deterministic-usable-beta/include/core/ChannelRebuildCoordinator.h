#ifndef CORE_CHANNEL_REBUILD_COORDINATOR_H
#define CORE_CHANNEL_REBUILD_COORDINATOR_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "core/StateDigest.h"
#include "net/SessionIdentityGuard.h"

namespace core {

// Single-owner control-plane transaction for replacing one channel's complete
// reconstruction state. It never builds or swaps the state itself: it validates
// the bounded evidence and issues a commit ticket to the owner that can perform
// the actual shadow-state swap atomically.
class ChannelRebuildCoordinator final {
public:
    struct Config final {
        std::uint64_t max_messages = 100'000'000;
        std::uint64_t max_elapsed_ns = 120'000'000'000;
    };

    enum class State : std::uint8_t {
        Idle,
        Requested,
        Building,
        SourceComplete,
        Verified,
        Committed,
        Failed,
    };

    enum class RequestResult : std::uint8_t {
        Started,
        AlreadyRequested,
        InvalidGuard,
        Terminal,
    };

    enum class StepResult : std::uint8_t {
        Accepted,
        InvalidState,
        NonContiguous,
        CapacityExceeded,
        DeadlineExceeded,
        PositionMismatch,
        InvalidEvidence,
    };

    enum class CommitResult : std::uint8_t {
        Committed,
        InvalidState,
        GuardChanged,
        SwapRejected,
        SwapException,
    };

    enum class Failure : std::uint8_t {
        None,
        NonContiguous,
        CapacityExceeded,
        DeadlineExceeded,
        PositionMismatch,
        InvalidEvidence,
        GuardChanged,
        SwapException,
    };

    struct Stats final {
        std::uint64_t requests = 0;
        std::uint64_t batches = 0;
        std::uint64_t messages_staged = 0;
        std::uint64_t verifications = 0;
        std::uint64_t commits = 0;
        std::uint64_t commit_rejections = 0;
        std::uint64_t failures = 0;
    };

    struct CommitTicket final {
        std::uint64_t generation = 0;
        std::string_view previous_session;
        std::string_view replacement_session;
        std::uint64_t first_sequence = 0;
        std::uint64_t next_sequence = 0;
        std::uint64_t message_count = 0;
        StateDigest digest{};
        bool followed_clean_close = false;
    };

    ChannelRebuildCoordinator() : ChannelRebuildCoordinator(Config{}) {}

    explicit ChannelRebuildCoordinator(Config config) : config_(config) {
        if (config_.max_messages == 0 || config_.max_elapsed_ns == 0) {
            throw std::invalid_argument("invalid channel rebuild bounds");
        }
    }

    [[nodiscard]] RequestResult request(
        const net::SessionIdentityGuard& guard,
        std::uint64_t now_ns) noexcept {
        if (state_ == State::Committed || state_ == State::Failed) {
            return RequestResult::Terminal;
        }
        if (guard.state() !=
                net::SessionIdentityGuard::State::ReplacementBlocked ||
            guard.current_session().empty() ||
            guard.candidate_session().empty()) {
            return RequestResult::InvalidGuard;
        }
        if (state_ != State::Idle) {
            return sessions_match(guard) ? RequestResult::AlreadyRequested
                                         : RequestResult::InvalidGuard;
        }
        copy(previous_, previous_length_, guard.current_session());
        copy(replacement_, replacement_length_, guard.candidate_session());
        followed_clean_close_ = guard.replacement_followed_clean_close();
        requested_ns_ = now_ns;
        ++generation_;
        ++stats_.requests;
        state_ = State::Requested;
        return RequestResult::Started;
    }

    [[nodiscard]] StepResult begin(std::uint64_t first_sequence,
                                   std::uint64_t now_ns) noexcept {
        if (state_ != State::Requested) return StepResult::InvalidState;
        if (expired(now_ns)) return fail(
            StepResult::DeadlineExceeded, Failure::DeadlineExceeded);
        first_sequence_ = first_sequence;
        next_sequence_ = first_sequence;
        state_ = State::Building;
        return StepResult::Accepted;
    }

    [[nodiscard]] StepResult record_batch(
        std::uint64_t first_sequence, std::uint64_t message_count,
        std::uint64_t now_ns) noexcept {
        if (state_ != State::Building) return StepResult::InvalidState;
        if (expired(now_ns)) return fail(
            StepResult::DeadlineExceeded, Failure::DeadlineExceeded);
        if (message_count == 0 || first_sequence != next_sequence_ ||
            message_count >
                std::numeric_limits<std::uint64_t>::max() - first_sequence) {
            return fail(StepResult::NonContiguous, Failure::NonContiguous);
        }
        if (message_count > config_.max_messages - total_messages_) {
            return fail(
                StepResult::CapacityExceeded, Failure::CapacityExceeded);
        }
        next_sequence_ += message_count;
        total_messages_ += message_count;
        ++stats_.batches;
        stats_.messages_staged += message_count;
        return StepResult::Accepted;
    }

    [[nodiscard]] StepResult check_deadline(
        std::uint64_t now_ns) noexcept {
        if (state_ != State::Building) return StepResult::InvalidState;
        if (expired(now_ns)) {
            return fail(
                StepResult::DeadlineExceeded, Failure::DeadlineExceeded);
        }
        return StepResult::Accepted;
    }

    [[nodiscard]] StepResult complete_source(
        std::uint64_t advertised_next_sequence,
        std::uint64_t now_ns) noexcept {
        if (state_ != State::Building) return StepResult::InvalidState;
        if (expired(now_ns)) return fail(
            StepResult::DeadlineExceeded, Failure::DeadlineExceeded);
        if (total_messages_ == 0 ||
            advertised_next_sequence != next_sequence_) {
            return fail(
                StepResult::PositionMismatch, Failure::PositionMismatch);
        }
        state_ = State::SourceComplete;
        return StepResult::Accepted;
    }

    [[nodiscard]] StepResult verify(
        std::uint64_t rebuilt_next_sequence, bool state_authoritative,
        bool consistency_valid, const StateDigest& digest) noexcept {
        if (state_ != State::SourceComplete) return StepResult::InvalidState;
        if (rebuilt_next_sequence != next_sequence_) {
            return fail(
                StepResult::PositionMismatch, Failure::PositionMismatch);
        }
        if (!state_authoritative || !consistency_valid) {
            return fail(
                StepResult::InvalidEvidence, Failure::InvalidEvidence);
        }
        digest_ = digest;
        ++stats_.verifications;
        state_ = State::Verified;
        return StepResult::Accepted;
    }

    template <typename SwapHandler>
    [[nodiscard]] CommitResult commit(
        net::SessionIdentityGuard& guard, SwapHandler&& swap_handler) {
        if (state_ != State::Verified) return CommitResult::InvalidState;
        if (!sessions_match(guard)) {
            fail_terminal(Failure::GuardChanged);
            return CommitResult::GuardChanged;
        }
        const CommitTicket ticket{
            generation_, previous_session(), replacement_session(),
            first_sequence_, next_sequence_, total_messages_, digest_,
            followed_clean_close_};
        try {
            if (!swap_handler(ticket)) {
                ++stats_.commit_rejections;
                return CommitResult::SwapRejected;
            }
        } catch (...) {
            fail_terminal(Failure::SwapException);
            return CommitResult::SwapException;
        }
        if (!guard.authorize_after_rebuild(replacement_session())) {
            fail_terminal(Failure::GuardChanged);
            return CommitResult::GuardChanged;
        }
        ++stats_.commits;
        state_ = State::Committed;
        return CommitResult::Committed;
    }

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] Failure last_failure() const noexcept { return last_failure_; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    [[nodiscard]] std::uint64_t next_sequence() const noexcept {
        return next_sequence_;
    }
    [[nodiscard]] std::string_view previous_session() const noexcept {
        return {previous_.data(), previous_length_};
    }
    [[nodiscard]] std::string_view replacement_session() const noexcept {
        return {replacement_.data(), replacement_length_};
    }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

private:
    static constexpr std::size_t session_width =
        net::SessionIdentityGuard::session_width;

    static void copy(std::array<char, session_width>& destination,
                     std::uint8_t& length, std::string_view source) noexcept {
        destination.fill(0);
        for (std::size_t index = 0; index < source.size(); ++index) {
            destination[index] = source[index];
        }
        length = static_cast<std::uint8_t>(source.size());
    }

    [[nodiscard]] bool sessions_match(
        const net::SessionIdentityGuard& guard) const noexcept {
        return guard.state() ==
                   net::SessionIdentityGuard::State::ReplacementBlocked &&
               guard.current_session() == previous_session() &&
               guard.candidate_session() == replacement_session();
    }

    [[nodiscard]] bool expired(std::uint64_t now_ns) const noexcept {
        return now_ns >= requested_ns_ &&
               now_ns - requested_ns_ > config_.max_elapsed_ns;
    }

    StepResult fail(StepResult result, Failure failure) noexcept {
        fail_terminal(failure);
        return result;
    }

    void fail_terminal(Failure failure) noexcept {
        last_failure_ = failure;
        state_ = State::Failed;
        ++stats_.failures;
    }

    Config config_;
    std::array<char, session_width> previous_{};
    std::array<char, session_width> replacement_{};
    std::uint8_t previous_length_ = 0;
    std::uint8_t replacement_length_ = 0;
    std::uint64_t requested_ns_ = 0;
    std::uint64_t generation_ = 0;
    std::uint64_t first_sequence_ = 0;
    std::uint64_t next_sequence_ = 0;
    std::uint64_t total_messages_ = 0;
    StateDigest digest_{};
    State state_ = State::Idle;
    Failure last_failure_ = Failure::None;
    bool followed_clean_close_ = false;
    Stats stats_{};
};

}  // namespace core

#endif
