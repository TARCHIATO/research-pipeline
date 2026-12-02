#pragma once
#include "research/risk_runtime.hpp"
#include <algorithm>
namespace research::risk_publications {
inline constexpr std::size_t capacity = 1024;
struct View final {
    Status status{Status::ok};
    RiskHistoryPolicy policy{RiskHistoryPolicy::session_retention};
    std::size_t retained{};
    std::uint64_t newest{}, oldest{}, forgotten_through{};
    bool full{}, exhausted{};
};
// Only accepted, contiguous versions enter this history. Each modulo slot owns
// exactly one full publication. An overwritten version can never match a newer
// slot and must be refused by the caller rather than treated as a new update.
class History final {
    std::array<RiskUpdate, capacity> updates_{};
    std::uint64_t newest_{};

  public:
    [[nodiscard]] const RiskUpdate* find(std::uint64_t version) const noexcept {
        if (!version)
            return nullptr;
        const auto& u = updates_[static_cast<std::size_t>((version - 1) % capacity)];
        return u.version == version ? &u : nullptr;
    }
    [[nodiscard]] View view(RiskHistoryPolicy policy) const noexcept {
        View out{};
        out.policy = policy;
        out.status = policy <= RiskHistoryPolicy::rolling_window ? Status::ok : Status::invalid;
        out.newest = newest_;
        out.retained = static_cast<std::size_t>(std::min<std::uint64_t>(newest_, capacity));
        out.oldest = newest_ ? newest_ - out.retained + 1 : 0;
        out.forgotten_through = out.oldest ? out.oldest - 1 : 0;
        out.full = out.retained == capacity;
        out.exhausted =
            newest_ == UINT64_MAX || (policy == RiskHistoryPolicy::session_retention && out.full);
        return out;
    }
    [[nodiscard]] bool insert(const RiskUpdate& u, RiskHistoryPolicy policy) noexcept {
        const auto state = view(policy);
        if (state.status != Status::ok || state.exhausted || u.version != newest_ + 1 ||
            u.expected_version != newest_)
            return false;
        updates_[static_cast<std::size_t>((u.version - 1) % capacity)] = u;
        newest_ = u.version;
        return true;
    }
};
} // namespace research::risk_publications
