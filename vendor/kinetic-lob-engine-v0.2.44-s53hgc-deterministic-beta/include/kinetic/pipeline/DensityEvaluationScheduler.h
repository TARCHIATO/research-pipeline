#pragma once

#include <cstdint>
#include <limits>

namespace kinetic::pipeline {

struct DensityEvaluationSchedule final {
  std::uint64_t max_events_between_evaluations{64U};
  std::uint64_t max_time_between_evaluations_ns{1'000'000U};
  std::uint64_t minimum_interval_ns{0U};
};

enum class DensityScheduleDisposition : std::uint8_t {
  Due = 0,
  Clean = 1,
  Waiting = 2,
  Throttled = 3,
  InvalidConfiguration = 4,
  InvalidRevision = 5,
  TimeRegression = 6,
};

enum class DensityScheduleTrigger : std::uint8_t {
  None = 0,
  Initial = 1,
  EventCount = 2,
  ElapsedTime = 3,
};

struct DensityScheduleDecision final {
  DensityScheduleDisposition disposition{
      DensityScheduleDisposition::InvalidConfiguration};
  DensityScheduleTrigger trigger{DensityScheduleTrigger::None};
  std::uint64_t observed_revision{};
  std::uint64_t evaluated_revision{};
  std::uint64_t pending_events{};
  std::uint64_t earliest_evaluation_ns{};
  std::uint64_t evaluation_deadline_ns{};
  std::uint64_t last_accepted_time_ns{};
  std::uint64_t time_regressions{};

  [[nodiscard]] bool due() const noexcept {
    return disposition == DensityScheduleDisposition::Due;
  }
};

class DensityEvaluationScheduler final {
public:
  explicit DensityEvaluationScheduler(
      const DensityEvaluationSchedule &schedule) noexcept
      : schedule_(schedule), valid_(validate(schedule)) {}

  [[nodiscard]] bool
  observeAppliedRevision(const std::uint64_t revision,
                         const std::uint64_t now_ns) noexcept {
    if (!valid_ || revision == 0U) {
      return false;
    }
    (void)acceptTimestamp(now_ns);
    if (revision == observed_revision_) {
      return false;
    }
    observed_revision_ = revision;
    if (pending_events_ != std::numeric_limits<std::uint64_t>::max()) {
      ++pending_events_;
    }
    dirty_ = true;
    if (!has_evaluation_) {
      evaluation_deadline_ns_ = now_ns;
    }
    return true;
  }

  [[nodiscard]] DensityScheduleDecision
  decision(const std::uint64_t now_ns) noexcept {
    if (!valid_) {
      return snapshot();
    }
    if (!acceptTimestamp(now_ns)) {
      DensityScheduleDecision result = snapshot();
      result.disposition = DensityScheduleDisposition::TimeRegression;
      return result;
    }
    DensityScheduleDecision result = snapshot();
    if (observed_revision_ == 0U) {
      result.disposition = DensityScheduleDisposition::InvalidRevision;
      return result;
    }
    if (!dirty_) {
      result.disposition = DensityScheduleDisposition::Clean;
      return result;
    }
    if (!has_evaluation_) {
      result.disposition = DensityScheduleDisposition::Due;
      result.trigger = DensityScheduleTrigger::Initial;
      return result;
    }
    if (now_ns < earliest_evaluation_ns_) {
      result.disposition = DensityScheduleDisposition::Throttled;
      return result;
    }
    if (schedule_.max_events_between_evaluations != 0U &&
        pending_events_ >= schedule_.max_events_between_evaluations) {
      result.disposition = DensityScheduleDisposition::Due;
      result.trigger = DensityScheduleTrigger::EventCount;
      return result;
    }
    if (schedule_.max_time_between_evaluations_ns != 0U &&
        now_ns >= evaluation_deadline_ns_) {
      result.disposition = DensityScheduleDisposition::Due;
      result.trigger = DensityScheduleTrigger::ElapsedTime;
      return result;
    }
    result.disposition = DensityScheduleDisposition::Waiting;
    return result;
  }

  [[nodiscard]] bool markEvaluated(const std::uint64_t revision,
                                   const std::uint64_t now_ns) noexcept {
    if (!valid_ || !acceptTimestamp(now_ns) || !dirty_ || revision == 0U ||
        revision != observed_revision_) {
      return false;
    }
    evaluated_revision_ = revision;
    pending_events_ = 0U;
    dirty_ = false;
    has_evaluation_ = true;
    earliest_evaluation_ns_ =
        saturatingAdd(now_ns, schedule_.minimum_interval_ns);
    evaluation_deadline_ns_ =
        schedule_.max_time_between_evaluations_ns == 0U
            ? std::numeric_limits<std::uint64_t>::max()
            : saturatingAdd(now_ns, schedule_.max_time_between_evaluations_ns);
    return true;
  }

  [[nodiscard]] bool reset(const std::uint64_t revision,
                           const std::uint64_t now_ns,
                           const bool require_evaluation) noexcept {
    if (!valid_ || revision == 0U || !acceptTimestamp(now_ns)) {
      return false;
    }
    observed_revision_ = revision;
    evaluated_revision_ = 0U;
    pending_events_ = require_evaluation && revision != 0U ? 1U : 0U;
    earliest_evaluation_ns_ = now_ns;
    evaluation_deadline_ns_ = now_ns;
    dirty_ = require_evaluation && revision != 0U;
    has_evaluation_ = false;
    return true;
  }

  [[nodiscard]] bool valid() const noexcept { return valid_; }
  [[nodiscard]] std::uint64_t timeRegressionCount() const noexcept {
    return time_regressions_;
  }

  [[nodiscard]] bool
  canAcceptTimestamp(const std::uint64_t now_ns) const noexcept {
    return !has_accepted_time_ || now_ns >= last_accepted_time_ns_;
  }

  [[nodiscard]] bool acceptTimestamp(const std::uint64_t now_ns) noexcept {
    if (!canAcceptTimestamp(now_ns)) {
      if (!has_rejected_time_ || now_ns != last_rejected_time_ns_) {
        if (time_regressions_ != std::numeric_limits<std::uint64_t>::max()) {
          ++time_regressions_;
        }
        last_rejected_time_ns_ = now_ns;
        has_rejected_time_ = true;
      }
      return false;
    }
    last_accepted_time_ns_ = now_ns;
    has_accepted_time_ = true;
    has_rejected_time_ = false;
    return true;
  }

private:
  [[nodiscard]] static bool
  validate(const DensityEvaluationSchedule &schedule) noexcept {
    const bool has_trigger = schedule.max_events_between_evaluations != 0U ||
                             schedule.max_time_between_evaluations_ns != 0U;
    const bool feasible_interval =
        schedule.max_time_between_evaluations_ns == 0U ||
        schedule.minimum_interval_ns <=
            schedule.max_time_between_evaluations_ns;
    return has_trigger && feasible_interval;
  }

  [[nodiscard]] static std::uint64_t
  saturatingAdd(const std::uint64_t left, const std::uint64_t right) noexcept {
    return left > std::numeric_limits<std::uint64_t>::max() - right
               ? std::numeric_limits<std::uint64_t>::max()
               : left + right;
  }

  [[nodiscard]] DensityScheduleDecision snapshot() const noexcept {
    DensityScheduleDecision result{};
    result.observed_revision = observed_revision_;
    result.evaluated_revision = evaluated_revision_;
    result.pending_events = pending_events_;
    result.earliest_evaluation_ns = earliest_evaluation_ns_;
    result.evaluation_deadline_ns = evaluation_deadline_ns_;
    result.last_accepted_time_ns = last_accepted_time_ns_;
    result.time_regressions = time_regressions_;
    return result;
  }

  DensityEvaluationSchedule schedule_{};
  std::uint64_t observed_revision_{};
  std::uint64_t evaluated_revision_{};
  std::uint64_t pending_events_{};
  std::uint64_t earliest_evaluation_ns_{};
  std::uint64_t evaluation_deadline_ns_{};
  std::uint64_t last_accepted_time_ns_{};
  std::uint64_t last_rejected_time_ns_{};
  std::uint64_t time_regressions_{};
  bool valid_{false};
  bool dirty_{false};
  bool has_evaluation_{false};
  bool has_accepted_time_{false};
  bool has_rejected_time_{false};
};

} // namespace kinetic::pipeline
