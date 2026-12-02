#ifndef NET_SESSION_IDENTITY_GUARD_H
#define NET_SESSION_IDENTITY_GUARD_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace net {

// Owns the transport-session identity for one logical feed channel. A changed
// MoldUDP64 session is not sequence continuity: it requires an independently
// authorized state rebuild before any packet from the replacement can enter
// sequence tracking or book mutation.
class SessionIdentityGuard final {
public:
    static constexpr std::size_t session_width = 10;

    enum class State : std::uint8_t {
        Unbound,
        Active,
        Closed,
        ReplacementBlocked,
    };

    enum class Event : std::uint8_t {
        Bound,
        Current,
        ReplacementDetected,
        ReplacementBlocked,
        InvalidSession,
    };

    struct Stats final {
        std::uint64_t sessions_bound = 0;
        std::uint64_t current_packets = 0;
        std::uint64_t replacements_detected = 0;
        std::uint64_t replacement_packets_blocked = 0;
        std::uint64_t replacements_after_clean_close = 0;
        std::uint64_t contradictory_candidates = 0;
        std::uint64_t replacements_authorized = 0;
        std::uint64_t invalid_sessions = 0;
    };

    explicit SessionIdentityGuard(std::string_view expected_session = {}) {
        if (expected_session.empty()) return;
        if (!valid(expected_session)) {
            throw std::invalid_argument("invalid expected MoldUDP64 session");
        }
        assign(current_, current_length_, expected_session);
        state_ = State::Active;
        ++stats_.sessions_bound;
    }

    [[nodiscard]] Event observe(std::string_view session) noexcept {
        if (!valid(session)) {
            ++stats_.invalid_sessions;
            return Event::InvalidSession;
        }
        if (state_ == State::Unbound) {
            assign(current_, current_length_, session);
            state_ = State::Active;
            ++stats_.sessions_bound;
            ++stats_.current_packets;
            return Event::Bound;
        }
        if (state_ == State::ReplacementBlocked) {
            ++stats_.replacement_packets_blocked;
            if (session != candidate_session()) {
                ++stats_.contradictory_candidates;
            }
            return Event::ReplacementBlocked;
        }
        if (session == current_session()) {
            ++stats_.current_packets;
            return Event::Current;
        }

        replacement_followed_clean_close_ = state_ == State::Closed;
        assign(candidate_, candidate_length_, session);
        state_ = State::ReplacementBlocked;
        ++stats_.replacements_detected;
        ++stats_.replacement_packets_blocked;
        if (replacement_followed_clean_close_) {
            ++stats_.replacements_after_clean_close;
        }
        return Event::ReplacementDetected;
    }

    [[nodiscard]] bool mark_closed(std::string_view session) noexcept {
        if (state_ != State::Active || session != current_session()) {
            return false;
        }
        state_ = State::Closed;
        return true;
    }

    // This is deliberately not called by ingestion. A future rebuild owner may
    // invoke it only after replacing all channel-scoped reconstruction state.
    [[nodiscard]] bool authorize_after_rebuild(
        std::string_view replacement) noexcept {
        if (state_ != State::ReplacementBlocked ||
            replacement != candidate_session()) {
            return false;
        }
        current_ = candidate_;
        current_length_ = candidate_length_;
        candidate_.fill(0);
        candidate_length_ = 0;
        replacement_followed_clean_close_ = false;
        state_ = State::Active;
        ++stats_.sessions_bound;
        ++stats_.replacements_authorized;
        return true;
    }

    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] std::string_view current_session() const noexcept {
        return {current_.data(), current_length_};
    }
    [[nodiscard]] std::string_view candidate_session() const noexcept {
        return {candidate_.data(), candidate_length_};
    }
    [[nodiscard]] bool replacement_followed_clean_close() const noexcept {
        return replacement_followed_clean_close_;
    }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

private:
    [[nodiscard]] static bool valid(std::string_view session) noexcept {
        return !session.empty() && session.size() <= session_width;
    }

    static void assign(std::array<char, session_width>& destination,
                       std::uint8_t& length,
                       std::string_view source) noexcept {
        destination.fill(0);
        std::copy(source.begin(), source.end(), destination.begin());
        length = static_cast<std::uint8_t>(source.size());
    }

    std::array<char, session_width> current_{};
    std::array<char, session_width> candidate_{};
    std::uint8_t current_length_ = 0;
    std::uint8_t candidate_length_ = 0;
    State state_ = State::Unbound;
    bool replacement_followed_clean_close_ = false;
    Stats stats_{};
};

}  // namespace net

#endif
