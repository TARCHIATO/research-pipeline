#pragma once
#include "research/dataset.hpp"
#include "research/native_features.hpp"
#include "research/sha256.hpp"
namespace research::native_dataset {
inline constexpr std::uint32_t schema = 1;
struct Frame final {
    std::uint32_t version{schema};
    std::uint64_t source_sequence{}, account_event{}, segment{}, snapshot_source{};
    Stamp account_basis{};         // Original authoritative image, never reinterpreted.
    data::FeatureState features{}; // Canonical snapshot flag for labels.
    constexpr bool operator==(const Frame&) const noexcept = default;
};
class Tape final {
    Identity identity_{};
    native_features::Stream stream_;
    std::span<Frame> frames_;
    std::size_t size_{};
    std::uint64_t segment_{}, snapshot_source_{}, source_{};
    Time now_{};
    Status fault_{Status::ok};
    [[nodiscard]] bool context(std::uint64_t, Time) noexcept;

  public:
    Tape(Identity i, data::FeatureConfig c, std::span<Frame> storage) noexcept
        : identity_(i), stream_(c), frames_(storage) {
        if (i.session == 0 || i.generation == 0 || i.instrument == 0 || c.tick.value <= 0 ||
            c.ttl.value == 0)
            fault_ = Status::invalid;
    }
    void invalidate(std::uint64_t source, Time now) noexcept;
    void snapshot(std::uint64_t source, Time now) noexcept;
    void observe(std::uint64_t source, std::uint64_t account, const Observation&, Time) noexcept;
    [[nodiscard]] Status status() const noexcept {
        return fault_;
    }
    [[nodiscard]] std::span<const Frame> frames() const noexcept {
        return frames_.first(size_);
    }
    [[nodiscard]] const native_features::State& state() const noexcept {
        return stream_.state();
    }
};
struct Bytes final {
    std::array<std::byte, 256> bytes{};
    std::size_t size{};
    [[nodiscard]] std::span<const std::byte> view() const noexcept {
        return {bytes.data(), size};
    }
};
[[nodiscard]] Result<Bytes> encode(const Frame&) noexcept;
[[nodiscard]] Result<Frame> decode(std::span<const std::byte>) noexcept;
[[nodiscard]] Result<provenance::Digest> digest(std::span<const Frame>) noexcept;
// Fully caller-owned workspaces. Only frames available by cutoff affect labels.
[[nodiscard]] Result<std::size_t> labels(std::span<const Frame>, const data::LabelConfig&,
                                         Time cutoff, std::span<Observation>,
                                         std::span<data::LabelRequest>,
                                         std::span<data::QuoteMetadata>,
                                         std::span<data::LabelRow>) noexcept;
} // namespace research::native_dataset
