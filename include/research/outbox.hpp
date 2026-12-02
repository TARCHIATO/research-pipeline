#pragma once
#include "research/fixed_table.hpp"
namespace research {
class SessionEngine;
class RecordedRuntime;
struct Event;
enum class DispatchKind : std::uint8_t { order = 1, cancel = 2 };
enum class DispatchTif : std::uint8_t { none, ioc };
enum class DispatchStage : std::uint8_t { prepare = 1, result = 2, resolve = 3, close = 4 };
enum class Handoff : std::uint8_t { not_sent, handed_off, uncertain };
enum class DispatchPhase : std::uint8_t {
    prepared,
    blocked,
    not_sent,
    handed_off,
    uncertain,
    observed,
    closed
};
struct DispatchRecord final {
    DispatchStage stage{DispatchStage::prepare};
    std::uint64_t id{}, authority{}, boot{};
    DispatchKind kind{DispatchKind::order};
    std::uint64_t reference{}, payload_hash{}, account_sequence{}, account_digest{};
    Time checked{}, handoff{};
    Handoff outcome{Handoff::not_sent};
    Status gate{Status::ok};
};
struct DispatchCommand final {
    DispatchKind kind{DispatchKind::order};
    std::uint64_t attempt{}, reference{}, payload_hash{};
    OrderRequest order{};
    DispatchTif tif{DispatchTif::ioc};
    Price limit{};
    Money maximum_fee_per_asset{};
    Time cancel_requested{}, valid_until{};
};
struct DispatchAttempt final {
    DispatchCommand command{};
    std::uint64_t boot{}, account_sequence{}, account_digest{};
    DispatchPhase phase{DispatchPhase::prepared};
    Status reason{Status::ok};
    Time prepared{}, checked{}, handoff{}, received{};
    bool late{};
};
struct OutboxView final {
    std::uint64_t attempts{}, prepared{}, blocked{}, not_sent{}, handed_off{}, uncertain{},
        observed{}, closed{}, contradictions{};
    constexpr bool operator==(const OutboxView&) const noexcept = default;
};
[[nodiscard]] Result<DispatchCommand> dispatch_command(const SessionEngine&, DispatchKind,
                                                       std::uint64_t) noexcept;
/** Bounded intent lifecycle with explicit admission and reservation state; not a broker acknowledgement. */
class OutboxBook final {
    FixedTable<DispatchAttempt, 16384> attempts_{};
    FixedTable<std::uint64_t, 4096> orders_{};
    FixedTable<std::uint64_t, 8192> cancels_{};
    std::uint64_t counter_{}, contradictions_{}, contradiction_event_{};
    std::array<std::uint64_t, 7> phase_counts_{};
    friend class RecordedRuntime;
    [[nodiscard]] DispatchAttempt* mutable_find(std::uint64_t id) noexcept {
        return attempts_.find(id);
    }
    void set_phase(DispatchAttempt& a, DispatchPhase next) noexcept {
        if (a.phase == next)
            return;
        --phase_counts_[static_cast<std::size_t>(a.phase)];
        ++phase_counts_[static_cast<std::size_t>(next)];
        a.phase = next;
    }

  public:
    [[nodiscard]] std::uint64_t next_id() const noexcept {
        return counter_ + 1;
    }
    [[nodiscard]] const DispatchAttempt* find(std::uint64_t id) const noexcept {
        return attempts_.find(id);
    }
    [[nodiscard]] const DispatchAttempt* latest(DispatchKind kind,
                                                std::uint64_t ref) const noexcept;
    [[nodiscard]] Status prepare(const DispatchRecord&, const DispatchCommand&, Status, Time,
                                 std::uint64_t, std::uint64_t) noexcept;
    [[nodiscard]] Status finish(const DispatchRecord&, Time, std::uint64_t, std::uint64_t,
                                std::uint64_t) noexcept;
    void restart() noexcept;
    [[nodiscard]] bool possible_handoff(std::uint64_t order) const noexcept;
    void settle_closed(std::uint64_t order) noexcept;
    [[nodiscard]] bool observe(const Event&, Status) noexcept;
    [[nodiscard]] OutboxView view() const noexcept;
};
} // namespace research
