#pragma once

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

namespace lob::domain {

// StrongId deliberately exposes no arithmetic. Venue identifiers, engine
// identifiers, and sequence numbers are opaque values even when their wire
// representations happen to use the same integer width.
template <typename Tag, std::unsigned_integral Representation>
class StrongId final {
public:
    using representation_type = Representation;

    constexpr StrongId() noexcept = default;
    explicit constexpr StrongId(Representation value) noexcept : value_(value) {}

    [[nodiscard]] constexpr Representation value() const noexcept {
        return value_;
    }

    explicit constexpr operator Representation() const noexcept {
        return value_;
    }

    [[nodiscard]] friend constexpr bool operator==(
        StrongId,
        StrongId) noexcept = default;

    [[nodiscard]] friend constexpr auto operator<=> (
        StrongId,
        StrongId) noexcept = default;

private:
    Representation value_{};
};

// Explicit hash object for maps that intentionally key by one identifier
// domain. Avoiding a generic std::hash specialization keeps that choice visible
// at each lookup table declaration.
template <typename StrongIdentifier>
struct StrongIdHash final {
    [[nodiscard]] constexpr std::size_t operator()(
        StrongIdentifier identifier) const noexcept {
        using Representation = typename StrongIdentifier::representation_type;
        return std::hash<Representation>{}(identifier.value());
    }
};

static_assert(std::is_trivially_copyable_v<StrongId<struct ExampleTag, std::uint64_t>>);
static_assert(std::is_standard_layout_v<StrongId<struct LayoutTag, std::uint32_t>>);

}  // namespace lob::domain
