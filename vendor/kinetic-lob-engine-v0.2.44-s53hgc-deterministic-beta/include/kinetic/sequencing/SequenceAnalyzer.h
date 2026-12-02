#pragma once

#include <array>
#include <cstdint>

namespace kinetic::sequencing {

enum class Disposition : std::uint8_t {
    First = 0,
    Contiguous = 1,
    Gap = 2,
    Duplicate = 3,
    Reorder = 4,
    SessionChanged = 5,
    Invalid = 6,
};

struct Observation final {
    Disposition disposition{Disposition::Invalid};
    std::uint64_t expected_sequence{};
    std::uint64_t received_sequence{};
    std::uint64_t missing_first{};
    std::uint64_t missing_last{};
    std::uint64_t session_id{};
};

class SequenceAnalyzer final {
public:
    [[nodiscard]] Observation observe(std::uint64_t session_id,
                                      std::uint64_t sequence) noexcept;
    void seed(std::uint64_t session_id, std::uint64_t next_sequence) noexcept;
    void reset() noexcept;
    [[nodiscard]] bool initialized() const noexcept { return initialized_; }
    [[nodiscard]] std::uint64_t expected() const noexcept { return expected_; }

private:
    static constexpr std::size_t kRecentCapacity = 64U;

    [[nodiscard]] bool wasRecent(std::uint64_t sequence) const noexcept;
    void remember(std::uint64_t sequence) noexcept;

    bool initialized_{false};
    std::uint64_t session_id_{0U};
    std::uint64_t expected_{0U};
    std::array<std::uint64_t, kRecentCapacity> recent_{};
    std::size_t recent_size_{0U};
    std::size_t recent_cursor_{0U};
};

}  // namespace kinetic::sequencing
