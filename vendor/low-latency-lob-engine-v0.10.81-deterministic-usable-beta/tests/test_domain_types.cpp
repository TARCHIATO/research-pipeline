#include <array>
#include <cassert>
#include <compare>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <type_traits>
#include <unordered_map>

#include "lob/domain/SourceContext.h"

namespace {

using namespace lob::domain;

constexpr auto session_text = std::string_view{"0123456789"};
constexpr auto session = SessionId::from_text(session_text);

static_assert(session.has_value());
static_assert(session->view() == session_text);
static_assert(!SessionId::from_text("SHORT").has_value());
static_assert(!SessionId::from_text("SESSION-TOO-LONG").has_value());

static_assert(std::is_constructible_v<OrderId, std::uint64_t>);
static_assert(!std::is_convertible_v<std::uint64_t, OrderId>);
static_assert(!std::is_convertible_v<OrderId, std::uint64_t>);
static_assert(!std::is_assignable_v<OrderId&, MatchId>);

template <typename Left, typename Right>
concept EqualityComparableWith = requires(Left left, Right right) {
    left == right;
};

// Different identifier domains must not even be comparable.
static_assert(!EqualityComparableWith<OrderId, MatchId>);

void test_identifier_domains() {
    const OrderId first{42};
    const OrderId same{42};
    const OrderId later{43};

    assert(first == same);
    assert(first < later);
    assert(first.value() == 42);

    std::unordered_map<OrderId, int, StrongIdHash<OrderId>> orders;
    orders.emplace(first, 7);
    assert(orders.at(same) == 7);
}

void test_exact_session_identity() {
    constexpr SessionId::Storage padded_bytes{
        'N', 'A', 'S', 'D', 'A', 'Q', ' ', ' ', ' ', ' '};
    constexpr SessionId padded{padded_bytes};
    constexpr auto textual = SessionId::from_text("NASDAQ    ");

    static_assert(textual.has_value());
    static_assert(*textual == padded);
    static_assert(textual->bytes()[6] == ' ');

    const SessionId::Storage embedded_zero{
        'A', 'B', '\0', 'C', 'D', 'E', 'F', 'G', 'H', 'I'};
    const SessionId binary{embedded_zero};
    assert(binary.view().size() == SessionId::width);
    assert(binary.view()[2] == '\0');
}

void test_fixed_point_price() {
    constexpr auto bid = Price::from(1'234'500, 4);
    constexpr auto ask = Price::from(1'234'600, 4);
    constexpr auto other_scale = Price::from(123'450, 3);

    static_assert(bid.has_value());
    static_assert(ask.has_value());
    static_assert(other_scale.has_value());
    static_assert(!Price::from(1, 19).has_value());
    static_assert(bid->compare(*ask) == std::strong_ordering::less);
    static_assert(!bid->compare(*other_scale).has_value());

    assert(bid->mantissa() == 1'234'500);
    assert(bid->scale() == 4);
    assert(*bid != *other_scale);
}

void test_source_context_clock_domains() {
    constexpr SourceIdentity identity{
        FeedId{1},
        ChannelId{7},
        *session,
        TradingDay{20260813},
    };

    constexpr SourceContext capture_context{
        identity,
        FeedSequence{1001},
        ExchangeTimestamp{34'000'000'000},
        CaptureTimestamp{1'700'000'000'000'000'000ULL},
        std::nullopt,
    };

    static_assert(capture_context.source == identity);
    static_assert(capture_context.feed_sequence.value() == 1001);
    static_assert(capture_context.capture_timestamp.has_value());
    static_assert(!capture_context.receive_timestamp.has_value());

    const SourceContext received_context{
        identity,
        FeedSequence{1001},
        ExchangeTimestamp{34'000'000'000},
        CaptureTimestamp{1'700'000'000'000'000'000ULL},
        ReceiveTimestamp{1'700'000'000'000'000'125ULL},
    };

    assert(received_context.receive_timestamp->value()
           > received_context.capture_timestamp->value());
    assert(received_context != capture_context);
}

}  // namespace

int main() {
    test_identifier_domains();
    test_exact_session_identity();
    test_fixed_point_price();
    test_source_context_clock_domains();
    std::cout << "Domain type tests passed\n";
    return 0;
}
