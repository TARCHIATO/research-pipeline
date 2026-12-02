#include "research/native_scenario.hpp"
#include <algorithm>
#include <bit>
#include <limits>
namespace research::native_scenario {
namespace {
Segment segment(std::uint32_t n) noexcept {
    return n < warmup           ? Segment::warmup
           : n < warmup + score ? Segment::score
                                : Segment::liquidation;
}
} // namespace
bool valid(PublicId id) noexcept {
    return id.family <= Family::thinning_liquidity && id.ordinal < 32 &&
           id.epoch.value >= 1000000000 &&
           id.epoch.value <= static_cast<std::uint64_t>(INT64_MAX) -
                                 static_cast<std::uint64_t>(total) * cadence - 205;
}
provenance::Digest public_key(PublicId id) {
    if (!valid(id))
        throw std::invalid_argument("public scenario identity");
    return provenance::sha256(
        "RPNATIVEPUBLIC050\n" + provenance::hex(provenance::sha256(contract)) + "\n" +
        std::to_string(static_cast<unsigned>(id.family)) + " " + std::to_string(id.ordinal) + "\n");
}
Generator::Generator(PublicId id) : Generator(id, public_key(id)) {}
Generator::Generator(PublicId id, provenance::Digest key) : id_(id), key_(key) {
    if (!valid(id))
        throw std::invalid_argument("keyed scenario identity");
    const auto initial = native_protocol::draw(key_, 3, 2);
    if (!initial)
        throw std::runtime_error("public scenario random initialization");
    latent_ = initial.value ? 1 : -1;
}
Result<Quote> Generator::next() noexcept {
    if (fault_ != Status::ok)
        return {{}, fault_};
    if (next_ == total)
        return {{}, Status::unavailable};
    Quote q{};
    q.tick = next_;
    q.segment = segment(next_);
    q.event = {id_.epoch.value + static_cast<std::uint64_t>(next_) * cadence};
    q.available = {q.event.value + 205};
    Truth t{};
    std::uint64_t volume{};
    std::int32_t spread = 2, signal = 0;
    bool thin = false;
    if (q.segment == Segment::warmup) {
        mid_ = static_cast<std::int32_t>((next_ / 100) % 5);
        q.bid_size = 1000;
        q.ask_size = 100;
        volume = 1;
    } else {
        const auto s = next_ - warmup;
        std::array<std::uint64_t, 8> lanes{};
        for (std::uint64_t lane = 0; lane < 8; ++lane) {
            const auto draw =
                native_protocol::draw(key_, 8 * static_cast<std::uint64_t>(s) + lane, 1000);
            if (!draw) {
                fault_ = draw.status;
                return {{}, fault_};
            }
            lanes[lane] = draw.value;
        }
        t.previous_latent = latent_;
        t.bias = id_.family == Family::null ? 0 : id_.family == Family::weak ? 50 : 150;
        if (id_.family == Family::decay)
            t.bias = static_cast<std::int32_t>(150 * (s < 5000 ? 5000 - s : 0) / 5000);
        const bool cluster = id_.family == Family::clustered_volatility && (s / 500) % 2 == 1;
        t.move_rate = cluster ? 100 : 20;
        t.proposed_delta =
            lanes[1] < static_cast<std::uint64_t>(t.move_rate)
                ? (static_cast<std::int64_t>(lanes[2]) < 500 + t.bias * latent_ ? 1 : -1)
                : 0;
        if (id_.family == Family::adverse_gap && s == 5000)
            t.gap = -32 * latent_;
        auto proposed = mid_ + t.proposed_delta + t.gap;
        t.reflected = proposed > 64 || proposed < -64;
        mid_ = proposed > 64 ? 128 - proposed : proposed < -64 ? -128 - proposed : proposed;
        if (lanes[0] < 1)
            latent_ = -latent_;
        t.latent = latent_;
        signal = latent_;
        if (id_.family == Family::inverted && s >= 5000)
            signal = -signal;
        thin = q.segment == Segment::score && id_.family == Family::thinning_liquidity &&
               s >= 5000 && s < 7000;
        t.stress =
            q.segment == Segment::score &&
            (cluster || thin || (id_.family == Family::adverse_gap && s >= 5000 && s < 5100));
        spread = t.stress ? 8 : 2;
        q.bid_size = static_cast<std::uint64_t>((thin ? 10 : 550) + (thin ? 6 : 300) * signal);
        q.ask_size = static_cast<std::uint64_t>((thin ? 10 : 550) - (thin ? 6 : 300) * signal);
        volume = thin ? 0 : 10;
    }
    q.bid = 10000 + mid_ - spread / 2;
    q.ask = 10000 + mid_ + spread / 2;
    q.executed_bid = std::min(volume / 2, previous_bid_);
    q.executed_ask = volume - q.executed_bid;
    if (q.executed_ask > previous_ask_) {
        q.executed_ask = previous_ask_;
        q.executed_bid = volume - q.executed_ask;
    }
    if (q.executed_bid > previous_bid_ || q.executed_ask > previous_ask_ || !valid(q)) {
        fault_ = Status::invalid;
        return {{}, fault_};
    }
    previous_bid_ = q.bid_size;
    previous_ask_ = q.ask_size;
    truth_ = t;
    ++next_;
    return {q, Status::ok};
}
bool valid(const Quote& q) noexcept {
    if (q.tick >= total || q.segment != segment(q.tick) ||
        q.event.value < 1000000000 + static_cast<std::uint64_t>(q.tick) * cadence ||
        q.event.value > static_cast<std::uint64_t>(INT64_MAX) - 205 ||
        q.available.value != q.event.value + 205 || q.bid < 9932 || q.ask > 10068 || q.bid >= q.ask)
        return false;
    const auto spread = q.ask - q.bid, mid = (q.ask + q.bid) / 2 - 10000;
    if ((spread != 2 && spread != 8) || mid < -64 || mid > 64 || q.bid_size == 0 ||
        q.ask_size == 0 || q.bid_size > 1100 || q.ask_size > 1100 || q.executed_bid > 10 ||
        q.executed_ask > 10)
        return false;
    const auto depth = q.bid_size + q.ask_size, volume = q.executed_bid + q.executed_ask;
    if (q.segment == Segment::warmup)
        return spread == 2 && q.bid_size == 1000 && q.ask_size == 100 && volume == 1;
    if (depth != 1100 && depth != 20)
        return false;
    if (q.segment == Segment::liquidation)
        return spread == 2 && depth == 1100 && volume == 10;
    return (volume == 0 || volume == 10) && (depth != 20 || volume == 0);
}
Result<Bytes> encode(const Quote& q) noexcept {
    if (!valid(q))
        return {{}, Status::invalid};
    Bytes b{};
    auto put = [&](std::uint64_t x, std::size_t n) {
        for (std::size_t k = 0; k < n; ++k)
            b.bytes[b.size++] = static_cast<std::byte>(x >> (8 * k));
    };
    put(1, 4);
    put(q.tick, 4);
    put(static_cast<unsigned>(q.segment), 1);
    put(q.event.value, 8);
    put(q.available.value, 8);
    put(std::bit_cast<std::uint64_t>(q.bid), 8);
    put(std::bit_cast<std::uint64_t>(q.ask), 8);
    put(q.bid_size, 8);
    put(q.ask_size, 8);
    put(q.executed_bid, 8);
    put(q.executed_ask, 8);
    return {b, Status::ok};
}
Result<Quote> decode(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() != 73)
        return {{}, Status::invalid};
    std::size_t at{};
    auto get = [&](std::size_t n) {
        std::uint64_t x{};
        for (std::size_t k = 0; k < n; ++k)
            x |= static_cast<std::uint64_t>(std::to_integer<unsigned>(bytes[at++])) << (8 * k);
        return x;
    };
    if (get(4) != 1)
        return {{}, Status::invalid};
    Quote q{};
    q.tick = static_cast<std::uint32_t>(get(4));
    q.segment = static_cast<Segment>(get(1));
    q.event = {get(8)};
    q.available = {get(8)};
    q.bid = std::bit_cast<std::int64_t>(get(8));
    q.ask = std::bit_cast<std::int64_t>(get(8));
    q.bid_size = get(8);
    q.ask_size = get(8);
    q.executed_bid = get(8);
    q.executed_ask = get(8);
    return {q, valid(q) ? Status::ok : Status::invalid};
}
} // namespace research::native_scenario
