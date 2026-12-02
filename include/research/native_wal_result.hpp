#pragma once
#include "research/native_result.hpp"
namespace research::native_execution {
inline constexpr std::size_t wal_batches = (native_scenario::total + 255) / 256;
inline constexpr std::size_t wal_commands = wal_batches + 1;
inline constexpr std::size_t wal_max_bytes =
    32768 + 73 * native_scenario::total + 198 * wal_commands;
inline constexpr std::size_t wal_result_max_bytes = 32896;
struct WalInfo final {
    Digest hash{}, last_output{};
    std::uint64_t bytes{}, commands{};
};
struct WalResult final {
    View result;
    WalInfo wal;
    std::string_view inner;
};
inline std::uint64_t wal_size(std::size_t source_config_size) {
    return 333 + source_config_size + 73 * native_scenario::total + 198 * wal_commands;
}
inline std::string wal_name(Case c) {
    if (!native_campaign::valid(c) || c.cohort == native_design::Cohort::train)
        throw std::invalid_argument("wal065 case");
    return std::to_string(static_cast<unsigned>(c.cohort)) + "-" + std::to_string(c.family) + "-" +
           std::to_string(c.ordinal) + "-" + std::to_string(c.candidate) + ".wal";
}
inline std::string encode_wal_result(std::string_view inner, WalInfo w) {
    std::string b = "RPWX065\n";
    detail::put(b, 1, 4);
    detail::put(b, w.bytes, 8);
    detail::put(b, w.commands, 8);
    detail::hash(b, w.hash);
    detail::hash(b, w.last_output);
    detail::put(b, inner.size(), 4);
    b.append(inner);
    detail::hash(b, provenance::sha256(b));
    return b;
}
inline WalResult decode_wal_result(std::string_view b) {
    if (b.size() < 645 || b.size() > wal_result_max_bytes || !b.starts_with("RPWX065\n"))
        throw std::invalid_argument("wal065 result envelope");
    std::size_t at = 8;
    if (detail::get(b, at, 4) != 1)
        throw std::invalid_argument("wal065 schema");
    WalInfo w{};
    w.bytes = detail::get(b, at, 8);
    w.commands = detail::get(b, at, 8);
    w.hash = detail::hash(b, at);
    w.last_output = detail::hash(b, at);
    auto n = detail::get(b, at, 4);
    if (at + n + 32 != b.size())
        throw std::invalid_argument("wal065 result size");
    auto inner = b.substr(at, n);
    auto v = decode_result(inner);
    if (w.bytes != wal_size(v.source_config.size()) || w.bytes > wal_max_bytes ||
        w.commands != wal_commands || w.hash == Digest{} || w.last_output == Digest{} ||
        encode_wal_result(inner, w) != b)
        throw std::invalid_argument("wal065 result binding");
    return {v, w, inner};
}
// Streaming structural validation; full deterministic actor replay is an explicit separate
// operation.
void inspect_wal(const std::filesystem::path&, const WalResult&);
void inspect_wal_input(native_actor_journal::ClosedInput&, const WalResult&);
class WalExecutor;
class DurableOutcome final {
    std::string bytes_;
    explicit DurableOutcome(std::string b) : bytes_(std::move(b)) {}
    friend class WalExecutor;

  public:
    [[nodiscard]] std::string_view bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] WalResult view() const {
        return decode_wal_result(bytes_);
    }
};
} // namespace research::native_execution
