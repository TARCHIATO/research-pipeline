#pragma once
#include "research/risk_producer.hpp"
#include "research/service.hpp"
namespace research::risk_diagnostics {
inline constexpr std::uint32_t schema = 1;
enum class Action : std::uint8_t { none, restart, sample, barrier };
enum class Barrier : std::uint8_t { none, snapshot, boot, service };
enum Incident : std::uint64_t {
    unsupported = 1,
    not_started = 2,
    warming = 4,
    restart_required = 8,
    barrier_pending = 16,
    broken_stream = 32,
    expired = 64,
    sigma_rejected = 128,
    numeric = 256,
    future = 512,
    account_refused = 1024,
    withdrawal = 2048,
    source_issue = 4096,
    service_blocked = 8192,
    boot_required = 16384,
    incomplete = 32768,
    counter_saturated = 65536,
    account_model_issue = 131072
};
inline void increment(std::uint64_t& value, bool& saturated) noexcept {
    if (value == UINT64_MAX)
        saturated = true;
    else
        ++value;
}
struct Counters final {
    std::uint64_t source_inputs{}, steps{}, restart_attempts{}, successful_restarts{}, samples{},
        barriers{}, emitted_updates{}, accepted_estimates{}, account_refusals{},
        withdrawal_events{}, fresh_duplicates{}, failed_ingestions{}, expiry_transitions{},
        warming_steps{}, estimate_failures{};
    constexpr bool operator==(const Counters&) const noexcept = default;
};
struct Meta final {
    std::uint64_t source_sequence{}, account_sequence{};
    Time available{};
    std::uint8_t kind{};
    constexpr bool operator==(const Meta&) const noexcept = default;
};
struct Report final {
    bool defined{}, emitted_update{}, valid_inputs{}, accepted{}, deadline_defined{};
    Action action{Action::none};
    Barrier barrier{Barrier::none};
    Status cause{Status::ok}, ingest{Status::unavailable}, estimate_status{Status::unavailable},
        account_status{Status::unavailable};
    risk_estimator::Reason estimate_reason{risk_estimator::Reason::not_started};
    Meta input{};
    std::uint64_t expected_version{}, proposed_version{}, account_version{};
    std::uint32_t returns{}, flags{};
    Time begin{}, end{}, deadline{};
    Price raw_sigma{};
    Quantity raw_volume{}, haircutted_volume{};
    constexpr bool operator==(const Report&) const noexcept = default;
};
struct Source final {
    bool defined{};
    Meta input{};
    Status status{Status::unavailable};
    std::uint64_t outputs{};
    constexpr bool operator==(const Source&) const noexcept = default;
};
struct Context final {
    Time asof{}, account_time{};
    std::uint64_t account_sequence{}, account_digest{}, publication_version{}, history_oldest{},
        history_forgotten{};
    std::size_t history_retained{};
    RiskHistoryPolicy history_policy{RiskHistoryPolicy::session_retention};
    Status account_model_status{Status::unsupported}, account_fault{Status::ok};
    ServicePhase service{ServicePhase::stopped};
    bool history_exhausted{}, service_required{}, requires_boot{}, poisoned{};
    constexpr bool operator==(const Context&) const noexcept = default;
};
struct State final {
    std::uint32_t version{schema};
    Status status{Status::unsupported}; // interface support, not authorization
    risk_producer::Config config{};
    std::uint64_t publisher{};
    Context context{};
    risk_estimator::Estimate estimate{};
    Counters counters{};
    Report last_step{}, last_barrier{}, last_refusal{}, last_fault{};
    Source last_source{};
    Meta unfinished_input{}, last_expiry{};
    Time estimate_deadline{}, last_expiry_deadline{};
    std::uint64_t current_incidents{unsupported}, recorded_incidents{};
    bool restart_needed{}, pending_barrier{}, pending_refusal{}, in_progress{},
        counters_saturated{}, deadline_defined{}, expiry_observed{};
};
// Observational only. All changes are reconstructed from the source WAL and
// consumed account outputs; no callback can grant an intent or consume credit.
class Monitor final {
    State state_{};
    void count(std::uint64_t& value) noexcept {
        increment(value, state_.counters_saturated);
        if (state_.counters_saturated)
            state_.recorded_incidents |= counter_saturated;
    }

  public:
    Monitor(risk_producer::Config c, std::uint64_t publisher) noexcept {
        state_.config = c;
        state_.publisher = publisher;
        state_.status = c.enabled ? Status::ok : Status::unsupported;
    }
    void begin(Meta) noexcept;
    void finish(Meta, Status, std::uint64_t outputs, bool blocked_service) noexcept;
    void observe(Action, Barrier, Status cause, const risk_producer::Proposal&, Meta,
                 Status account_status, std::uint64_t account_version) noexcept;
    [[nodiscard]] Time asof(Time account_time) const noexcept;
    [[nodiscard]] State read(const risk_estimator::Estimate&, Context, bool restart) const noexcept;
};
[[nodiscard]] bool equal(const State&, const State&) noexcept;
} // namespace research::risk_diagnostics
