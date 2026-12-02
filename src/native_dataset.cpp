#include "research/native_dataset.hpp"
#include <bit>
#include <cmath>
#include <type_traits>
namespace research::native_dataset {
bool Tape::context(std::uint64_t source, Time now) noexcept {
    if (fault_ != Status::ok)
        return false;
    if (source == 0 || source < source_ || now.value < now_.value) {
        fault_ = Status::gap;
        return false;
    }
    source_ = source;
    now_ = now;
    return true;
}
void Tape::invalidate(std::uint64_t source, Time now) noexcept {
    if (context(source, now))
        stream_.invalidate();
}
void Tape::snapshot(std::uint64_t source, Time now) noexcept {
    if (!context(source, now))
        return;
    if (segment_ == UINT64_MAX) {
        fault_ = Status::overflow;
        return;
    }
    ++segment_;
    snapshot_source_ = source;
    stream_.snapshot();
}
void Tape::observe(std::uint64_t source, std::uint64_t account, const Observation& q,
                   Time now) noexcept {
    if (!context(source, now))
        return;
    if (q.stamp.identity != identity_) {
        fault_ = Status::incompatible;
        return;
    }
    if (account == 0 || (size_ && (account <= frames_[size_ - 1].account_event ||
                                   source <= frames_[size_ - 1].source_sequence))) {
        fault_ = Status::gap;
        return;
    }
    if (size_ == frames_.size()) {
        fault_ = Status::capacity;
        return;
    }
    stream_.observe(q, now);
    frames_[size_++] = {
        schema, source, account, segment_, snapshot_source_, q.stamp, stream_.canonical()};
}
namespace {
struct Wire {
    std::span<std::byte> output{};
    std::span<const std::byte> input{};
    std::size_t at{};
    bool reading{}, good{true};
    template <class T> void scalar(T& value) noexcept {
        if constexpr (std::is_enum_v<T>) {
            auto v = static_cast<std::underlying_type_t<T>>(value);
            scalar(v);
            value = static_cast<T>(v);
        } else if constexpr (std::is_same_v<T, bool>) {
            std::uint8_t v = value ? 1 : 0;
            scalar(v);
            if (v > 1)
                good = false;
            value = v == 1;
        } else if constexpr (std::is_same_v<T, double>) {
            auto v = std::bit_cast<std::uint64_t>(value);
            scalar(v);
            value = std::bit_cast<double>(v);
        } else {
            using U = std::make_unsigned_t<T>;
            auto v = std::bit_cast<U>(value);
            if (reading)
                v = 0;
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                if (reading) {
                    if (at < input.size())
                        v |= static_cast<U>(static_cast<U>(std::to_integer<unsigned>(input[at]))
                                            << (8 * i));
                    else
                        good = false;
                } else if (at < output.size())
                    output[at] = static_cast<std::byte>((v >> (8 * i)) & 255U);
                else
                    good = false;
                ++at;
            }
            if (reading)
                value = std::bit_cast<T>(v);
        }
    }
    void stamp(Stamp& s) noexcept {
        scalar(s.identity.session);
        scalar(s.identity.generation);
        scalar(s.identity.instrument);
        scalar(s.sequence);
        scalar(s.exchange.value);
        scalar(s.available.value);
        scalar(s.quality);
        scalar(s.full_snapshot);
    }
    void frame(Frame& f) noexcept {
        scalar(f.version);
        scalar(f.source_sequence);
        scalar(f.account_event);
        scalar(f.segment);
        scalar(f.snapshot_source);
        stamp(f.account_basis);
        auto& s = f.features;
        scalar(s.version);
        stamp(s.quote.stamp);
        scalar(s.quote.bid.value);
        scalar(s.quote.ask.value);
        scalar(s.quote.bid_size.value);
        scalar(s.quote.ask_size.value);
        scalar(s.computed.value);
        scalar(s.valid_until.value);
        scalar(s.spread.value);
        scalar(s.spread_ticks.value);
        scalar(s.ofi_event.value);
        scalar(s.ofi_since_snapshot.value);
        scalar(s.imbalance);
        scalar(s.imbalance_known);
        scalar(s.status);
    }
};
bool valid(const Frame& f) noexcept {
    if (f.version != schema || f.source_sequence == 0 || f.account_event == 0 ||
        f.features.version != data::feature_schema || f.features.status > Status::unsupported ||
        f.account_basis.quality != Quality::valid || !f.account_basis.full_snapshot ||
        f.account_basis.sequence == 0 || f.account_basis.identity.session == 0 ||
        f.account_basis.identity.generation == 0 || f.account_basis.identity.instrument == 0 ||
        f.account_basis.exchange.value > f.account_basis.available.value ||
        f.features.quote.stamp.quality > Quality::invalid || !std::isfinite(f.features.imbalance))
        return false;
    auto basis = f.features.quote.stamp;
    basis.full_snapshot = f.account_basis.full_snapshot;
    basis.quality = f.account_basis.quality;
    if (basis != f.account_basis || f.features.computed.value < f.account_basis.available.value)
        return false;
    if (f.features.status == Status::ok) {
        if (f.segment == 0 || f.snapshot_source == 0 || f.snapshot_source > f.source_sequence ||
            !data::valid_quote(f.features.quote) ||
            f.features.valid_until.value < f.features.computed.value ||
            f.features.spread.value != f.features.quote.ask.value - f.features.quote.bid.value ||
            f.features.spread_ticks.value < 0 || !data::feature_vector(f.features))
            return false;
    } else if (f.features.quote.stamp.quality != Quality::invalid ||
               f.features.quote.stamp.full_snapshot) {
        return false;
    }
    return true;
}
} // namespace
Result<Bytes> encode(const Frame& original) noexcept {
    if (!valid(original))
        return {{}, Status::invalid};
    auto frame = original;
    Bytes out{};
    Wire w{out.bytes};
    w.frame(frame);
    out.size = w.at;
    return {out, w.good ? Status::ok : Status::overflow};
}
Result<Frame> decode(std::span<const std::byte> bytes) noexcept {
    Frame f{};
    Wire w{{}, bytes, 0, true, true};
    w.frame(f);
    return {f, w.good && w.at == bytes.size() && valid(f) ? Status::ok : Status::invalid};
}
Result<provenance::Digest> digest(std::span<const Frame> frames) noexcept {
    provenance::Sha256 hash;
    for (const auto& frame : frames) {
        const auto b = encode(frame);
        if (!b)
            return {{}, b.status};
        const auto s = hash.update(
            {reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()), b.value.size});
        if (s != Status::ok)
            return {{}, s};
    }
    return {hash.finish(), Status::ok};
}
Result<std::size_t> labels(std::span<const Frame> frames, const data::LabelConfig& c, Time cutoff,
                           std::span<Observation> quotes, std::span<data::LabelRequest> requests,
                           std::span<data::QuoteMetadata> workspace,
                           std::span<data::LabelRow> rows) noexcept {
    std::size_t n{};
    // Do not inspect future frame features, provenance or identities.
    for (; n < frames.size() && frames[n].account_basis.available.value <= cutoff.value; ++n) {
        if (n >= quotes.size() || n >= requests.size() || n >= workspace.size() || n >= rows.size())
            return {{}, Status::capacity};
        const auto& f = frames[n];
        if (!valid(f) ||
            (n &&
             (f.source_sequence <= frames[n - 1].source_sequence ||
              f.account_event <= frames[n - 1].account_event ||
              f.account_basis.available.value < frames[n - 1].account_basis.available.value ||
              f.segment < frames[n - 1].segment ||
              (f.segment == frames[n - 1].segment &&
               f.snapshot_source != frames[n - 1].snapshot_source) ||
              (f.segment != frames[n - 1].segment &&
               f.snapshot_source <= frames[n - 1].snapshot_source) ||
              (f.features.status == Status::ok &&
               ((f.segment == frames[n - 1].segment && f.features.quote.stamp.full_snapshot) ||
                (f.segment != frames[n - 1].segment && !f.features.quote.stamp.full_snapshot))))))
            return {{}, Status::invalid};
        quotes[n] = f.features.quote;
        requests[n] = {static_cast<std::uint64_t>(n) + 1, f.features, f.features.computed, n};
    }
    return data::make_labels(quotes.first(n), requests.first(n), c, cutoff, workspace.first(n),
                             rows.first(n));
}
} // namespace research::native_dataset
