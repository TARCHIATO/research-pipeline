#ifndef NET_RECOVERY_RETRY_SCHEDULER_H
#define NET_RECOVERY_RETRY_SCHEDULER_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "net/SequenceTracker.h"

namespace net {

class RecoveryRetryScheduler final {
public:
    struct Config final {
        std::size_t max_sessions = 8;
        std::uint32_t max_retries = 5;
        std::uint64_t initial_backoff_ns = 25'000'000;
        std::uint64_t max_backoff_ns = 1'000'000'000;
        std::uint64_t max_elapsed_ns = 10'000'000'000;
    };

    enum class ObserveResult : std::uint8_t {
        Scheduled,
        AlreadyScheduled,
        Blocked,
        CapacityExceeded,
        InvalidSession,
    };

    struct TickResult final {
        std::uint32_t attempts = 0;
        std::uint32_t recovered = 0;
        std::uint32_t still_pending = 0;
        std::uint32_t budgets_exhausted = 0;
        std::uint32_t terminal_failures = 0;

        [[nodiscard]] bool failed() const noexcept {
            return budgets_exhausted != 0 || terminal_failures != 0;
        }
    };

    struct Stats final {
        std::uint64_t sessions_scheduled = 0;
        std::uint64_t retry_attempts = 0;
        std::uint64_t recovered_sessions = 0;
        std::uint64_t budget_exhaustions = 0;
        std::uint64_t terminal_failures = 0;
        std::uint64_t capacity_exhaustions = 0;
    };

    explicit RecoveryRetryScheduler(Config config) : config_(config) {
        if (config_.max_sessions == 0 || config_.max_retries == 0 ||
            config_.initial_backoff_ns == 0 ||
            config_.max_backoff_ns < config_.initial_backoff_ns ||
            config_.max_elapsed_ns < config_.initial_backoff_ns) {
            throw std::invalid_argument("invalid recovery retry scheduler bounds");
        }
        entries_.resize(config_.max_sessions);
    }

    [[nodiscard]] ObserveResult observe_pending(
        std::string_view session, std::uint64_t now_ns) noexcept {
        if (session.empty() || session.size() > session_width) {
            return ObserveResult::InvalidSession;
        }
        for (const auto& entry : entries_) {
            if (!entry.occupied || entry.session_view() != session) continue;
            return entry.blocked ? ObserveResult::Blocked
                                 : ObserveResult::AlreadyScheduled;
        }
        for (auto& entry : entries_) {
            if (entry.occupied) continue;
            entry.occupied = true;
            entry.active = true;
            entry.session_length = static_cast<std::uint8_t>(session.size());
            std::copy(session.begin(), session.end(), entry.session.begin());
            entry.first_pending_ns = now_ns;
            entry.backoff_ns = config_.initial_backoff_ns;
            entry.next_retry_ns = saturating_add(now_ns, entry.backoff_ns);
            ++active_count_;
            ++stats_.sessions_scheduled;
            return ObserveResult::Scheduled;
        }
        ++stats_.capacity_exhaustions;
        return ObserveResult::CapacityExceeded;
    }

    template <typename RetryHandler>
    [[nodiscard]] TickResult tick(std::uint64_t now_ns,
                                  RetryHandler&& retry_handler) {
        TickResult result{};
        for (auto& entry : entries_) {
            if (!entry.active || now_ns < entry.next_retry_ns) continue;
            if (elapsed(now_ns, entry.first_pending_ns) >
                config_.max_elapsed_ns) {
                block(entry);
                ++result.budgets_exhausted;
                ++stats_.budget_exhaustions;
                continue;
            }

            ++entry.attempts;
            ++result.attempts;
            ++stats_.retry_attempts;
            SequenceEvent event = SequenceEvent::RECOVERY_FAILED;
            try {
                event = retry_handler(entry.session_view());
            } catch (...) {
                block(entry);
                ++result.terminal_failures;
                ++stats_.terminal_failures;
                continue;
            }
            if (event == SequenceEvent::GAP_RECOVERED) {
                release(entry);
                ++result.recovered;
                ++stats_.recovered_sessions;
                continue;
            }
            if (event != SequenceEvent::RECOVERY_PENDING) {
                block(entry);
                ++result.terminal_failures;
                ++stats_.terminal_failures;
                continue;
            }
            if (entry.attempts >= config_.max_retries ||
                elapsed(now_ns, entry.first_pending_ns) >=
                    config_.max_elapsed_ns) {
                block(entry);
                ++result.budgets_exhausted;
                ++stats_.budget_exhaustions;
                continue;
            }
            entry.backoff_ns = std::min(
                saturating_double(entry.backoff_ns), config_.max_backoff_ns);
            entry.next_retry_ns = saturating_add(now_ns, entry.backoff_ns);
            ++result.still_pending;
        }
        return result;
    }

    [[nodiscard]] bool has_pending() const noexcept {
        return active_count_ != 0;
    }
    [[nodiscard]] std::size_t pending_sessions() const noexcept {
        return active_count_;
    }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

private:
    static constexpr std::size_t session_width = 10;

    struct Entry final {
        std::array<char, session_width> session{};
        std::uint64_t first_pending_ns = 0;
        std::uint64_t next_retry_ns = 0;
        std::uint64_t backoff_ns = 0;
        std::uint32_t attempts = 0;
        std::uint8_t session_length = 0;
        bool occupied = false;
        bool active = false;
        bool blocked = false;

        [[nodiscard]] std::string_view session_view() const noexcept {
            return {session.data(), session_length};
        }
    };

    [[nodiscard]] static std::uint64_t saturating_add(
        std::uint64_t left, std::uint64_t right) noexcept {
        return right > std::numeric_limits<std::uint64_t>::max() - left
            ? std::numeric_limits<std::uint64_t>::max()
            : left + right;
    }

    [[nodiscard]] static std::uint64_t saturating_double(
        std::uint64_t value) noexcept {
        return value > std::numeric_limits<std::uint64_t>::max() / 2
            ? std::numeric_limits<std::uint64_t>::max()
            : value * 2;
    }

    [[nodiscard]] static std::uint64_t elapsed(
        std::uint64_t now, std::uint64_t first) noexcept {
        return now >= first ? now - first : 0;
    }

    void release(Entry& entry) noexcept {
        entry = Entry{};
        --active_count_;
    }

    void block(Entry& entry) noexcept {
        entry.active = false;
        entry.blocked = true;
        --active_count_;
    }

    Config config_;
    std::vector<Entry> entries_;
    std::size_t active_count_ = 0;
    Stats stats_{};
};

}  // namespace net

#endif
