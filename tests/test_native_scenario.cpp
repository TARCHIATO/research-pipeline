#include "research/native_dataset.hpp"
#include "research/native_scenario.hpp"
#include <iostream>
#include <set>
#include <vector>
using namespace research;
namespace ns = research::native_scenario;
namespace {
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
ns::Family family(unsigned n) {
    return static_cast<ns::Family>(n);
}
void config() {
    CHECK(ns::valid(ns::PublicId{}));
    CHECK(!ns::valid({family(8), 0, {1000000000}}));
    CHECK(!ns::valid({family(0), 32, {1000000000}}));
    CHECK(!ns::valid({family(0), 0, {0}}));
    CHECK(!ns::valid({family(0), 0, {UINT64_MAX}}));
    bool rejected = false;
    try {
        ns::Generator bad({family(8), 0, {1000000000}});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected);
    constexpr auto latest = static_cast<std::uint64_t>(INT64_MAX) -
                            static_cast<std::uint64_t>(ns::total) * ns::cadence - 205;
    CHECK(ns::valid({family(0), 0, {latest}}));
    CHECK(!ns::valid({family(0), 0, {latest + 1}}));
    ns::Generator edge({family(0), 0, {latest}});
    CHECK(edge.next());
    CHECK(ns::total == 80636 &&
          ns::contract.find("requires_new_experiment_freeze") != ns::contract.npos);
}
void random_test() {
    const auto key = ns::public_key({});
    std::array<std::uint64_t, 8> first{};
    for (unsigned n = 0; n < 8; ++n) {
        auto x = native_protocol::draw(key, n, 1000);
        CHECK(x);
        first[n] = x.value;
    }
    ns::Generator g({});
    for (unsigned n = 0; n < ns::warmup; ++n)
        CHECK(g.next());
    const auto q = g.next();
    CHECK(q);
    const auto t = g.evaluator_truth();
    CHECK(t.bias == 0 && t.move_rate == 20);
    CHECK(t.proposed_delta == (first[1] < 20 ? first[2] < 500 ? 1 : -1 : 0));
    const auto initial = native_protocol::draw(key, 3, 2);
    CHECK(t.previous_latent == (initial.value ? 1 : -1));
    CHECK(t.latent == (first[0] < 1 ? -t.previous_latent : t.previous_latent));
}
void public_cases() {
    std::set<std::string> keys;
    for (unsigned f = 0; f < 8; ++f)
        for (unsigned n = 0; n < 32; ++n)
            CHECK(
                keys.insert(provenance::hex(ns::public_key({family(f), n, {1000000000}}))).second);
    CHECK(keys.size() == 256);
    CHECK(ns::public_key({family(0), 0, {2000000000}}) == ns::public_key({}));
}
void warm() {
    ns::Generator a({}), b({family(7), 31, {1000000000}});
    for (unsigned n = 0; n < ns::warmup; ++n) {
        auto x = a.next(), y = b.next();
        CHECK(x && y && x.value == y.value);
        CHECK(x.value.bid == 9999 + static_cast<std::int64_t>((n / 100) % 5));
        CHECK(a.evaluator_truth() == ns::Truth{});
    }
}
void model(unsigned f) {
    ns::Generator g({family(f), 0, {1000000000}});
    ns::Quote previous{};
    unsigned gaps{}, thins{}, stresses{}, moves{}, reflections{};
    for (unsigned n = 0; n < ns::total; ++n) {
        const auto out = g.next();
        CHECK(out && ns::valid(out.value));
        const auto q = out.value;
        const auto t = g.evaluator_truth();
        CHECK(q.tick == n &&
              q.available.value == 1000000205 + static_cast<std::uint64_t>(n) * ns::cadence);
        if (n) {
            CHECK(q.executed_bid <= previous.bid_size && q.executed_ask <= previous.ask_size);
        }
        if (n >= ns::warmup) {
            const auto s = n - ns::warmup;
            const bool score = s < ns::score;
            CHECK(t.previous_latent == 1 || t.previous_latent == -1);
            CHECK(t.latent == 1 || t.latent == -1);
            const auto expected = f == 0   ? 0
                                  : f == 2 ? 50
                                  : f == 3
                                      ? static_cast<int>(150 * (s < 5000 ? 5000 - s : 0) / 5000)
                                      : 150;
            CHECK(t.bias == expected);
            CHECK(t.move_rate == ((f == 5 && (s / 500) % 2 == 1) ? 100 : 20));
            const bool stress =
                score && ((f == 5 && (s / 500) % 2 == 1) || (f == 6 && s >= 5000 && s < 5100) ||
                          (f == 7 && s >= 5000 && s < 7000));
            CHECK(t.stress == stress && q.ask - q.bid == (stress ? 8 : 2));
            stresses += stress;
            const bool thin = f == 7 && score && s >= 5000 && s < 7000;
            CHECK(q.bid_size + q.ask_size == (thin ? 20U : 1100U));
            thins += thin;
            const auto sign = f == 4 && s >= 5000 ? -t.latent : t.latent;
            CHECK(static_cast<std::int64_t>(q.bid_size) - static_cast<std::int64_t>(q.ask_size) ==
                  (thin ? 12 : 600) * sign);
            CHECK(q.executed_bid + q.executed_ask == (thin ? 0U : 10U));
            CHECK(t.gap == ((f == 6 && s == 5000) ? -32 * t.previous_latent : 0));
            gaps += t.gap != 0;
            const auto old_mid = (previous.bid + previous.ask) / 2 - 10000;
            const auto proposed = old_mid + t.proposed_delta + t.gap;
            CHECK((q.bid + q.ask) / 2 - 10000 == (proposed > 64    ? 128 - proposed
                                                  : proposed < -64 ? -128 - proposed
                                                                   : proposed));
            reflections += t.reflected;
            moves += t.proposed_delta != 0;
        }
        previous = q;
    }
    CHECK(g.position() == ns::total && !g.next() && g.status() == Status::ok);
    CHECK(moves > 0);
    CHECK(gaps == (f == 6 ? 1U : 0U));
    CHECK(thins == (f == 7 ? 2000U : 0U));
    if (f == 5)
        CHECK(stresses == 5000);
    (void)reflections;
}
void liquidation() {
    for (unsigned f = 0; f < 8; ++f) {
        ns::Generator g({family(f), 1, {1000000000}});
        for (unsigned n = 0; n < ns::total; ++n) {
            auto q = g.next();
            CHECK(q);
            if (n >= ns::warmup + ns::score)
                CHECK(q.value.segment == ns::Segment::liquidation &&
                      q.value.ask - q.value.bid == 2 &&
                      q.value.bid_size + q.value.ask_size == 1100 &&
                      q.value.executed_bid + q.value.executed_ask == 10);
        }
    }
}
void bounds() {
    for (unsigned f = 0; f < 8; ++f)
        for (unsigned k = 0; k < 3; ++k) {
            ns::Generator g({family(f), k, {1000000000}});
            for (unsigned n = 0; n < ns::total; ++n) {
                auto q = g.next();
                CHECK(q && q.value.bid >= 9932 && q.value.ask <= 10068);
            }
        }
}
void replay() {
    ns::Generator a({family(5), 2, {1000000000}}), b({family(5), 2, {2000000000}});
    for (unsigned n = 0; n < ns::total; ++n) {
        auto x = a.next(), y = b.next();
        CHECK(x && y);
        y.value.event.value -= 1000000000;
        y.value.available.value -= 1000000000;
        CHECK(x.value == y.value && a.evaluator_truth() == b.evaluator_truth());
    }
}
void codec() {
    ns::Generator g({family(6), 0, {1000000000}});
    for (unsigned n = 0; n < ns::total; ++n) {
        auto q = g.next();
        CHECK(q);
        auto b = ns::encode(q.value);
        CHECK(b && b.value.size == 73 && ns::decode(b.value.view()).value == q.value);
        if (n % 1000 == 0) {
            for (std::size_t k = 0; k < 73; ++k)
                CHECK(!ns::decode(b.value.view().first(k)));
            auto bad = b.value;
            bad.bytes[0] = std::byte{2};
            CHECK(!ns::decode(bad.view()));
            bad = b.value;
            bad.bytes[8] = std::byte{4};
            CHECK(!ns::decode(bad.view()));
            bad = b.value;
            bad.bytes[bad.size++] = std::byte{0};
            CHECK(!ns::decode(bad.view()));
        }
    }
}
void native() {
    for (unsigned f = 0; f < 8; ++f) {
        const ns::PublicId id{family(f), 0, {1000000000}};
        auto emitter = std::make_unique<ns::Emitter>(id);
        ns::Generator g(id);
        auto snap = emitter->snapshot();
        const auto profile = native_protocol::profile();
        NativeBookBridge<64> bridge(profile.native.bridge);
        kinetic::pipeline::KineticPipeline<64> m2(kinetic::pde::PdeParameters{});
        CHECK(bridge.bootstrap(m2, snap.snapshot, snap.available) == Status::ok);
        for (unsigned n = 0; n < ns::total; ++n) {
            const auto q = g.next().value;
            auto input = emitter->append(q);
            CHECK(input.count >= 2 && input.count <= 5 && input.kind == SourceKind::clocked_batch);
            std::uint64_t volume{};
            for (std::size_t k = 0; k < input.count; ++k) {
                const auto& e = input.events[k];
                CHECK(e.producer_timestamp_ns == 0);
                CHECK(bridge.apply(m2, e, input.available) == Status::ok);
                if (e.event_type == static_cast<std::uint8_t>(lob::domain::EventKind::ExecuteOrder))
                    volume += e.quantity;
            }
            const auto seen = bridge.quote(n + 1, q.event, q.available);
            CHECK(seen);
            CHECK(seen.value.bid.value == q.bid * 10000 && seen.value.ask.value == q.ask * 10000);
            CHECK(seen.value.bid_size.value == static_cast<std::int64_t>(q.bid_size) &&
                  seen.value.ask_size.value == static_cast<std::int64_t>(q.ask_size));
            CHECK(volume == q.executed_bid + q.executed_ask);
        }
        bool rejected = false;
        try {
            (void)emitter->append({});
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);
    }
}
void observer() {
    const auto c = native_protocol::profile();
    const ns::PublicId id{};
    auto emitter = std::make_unique<ns::Emitter>(id);
    ns::Generator generator(id);
    auto a = std::make_unique<SessionEngine>(c.account),
         b = std::make_unique<SessionEngine>(c.account);
    auto ra = std::make_unique<RecordedRuntime>(c), rb = std::make_unique<RecordedRuntime>(c);
    std::vector<native_dataset::Frame> storage(512);
    native_dataset::Tape tape(c.account.identity,
                              {c.native.bridge.tick_size, c.account.forecast.ttl}, storage);
    std::uint64_t seq{}, blocked{};
    auto append = [&](SourceInput i) {
        i.sequence = ++seq;
        std::vector<Event> ea, eb;
        const auto oa = ra->apply(
            i, [&]() -> const SessionEngine& { return *a; },
            [&](const Event& e) {
                ea.push_back(e);
                return a->apply(e);
            });
        const auto ob = rb->apply_observed(
            i, [&]() -> const SessionEngine& { return *b; },
            [&](const Event& e) {
                eb.push_back(e);
                auto out = b->apply(e);
                if (e.kind == EventKind::observation && out.status != Status::ok) {
                    ++blocked;
                    CHECK(b->observation_event_sequence() == e.sequence);
                }
                return out;
            },
            tape);
        CHECK(oa.source_status == ob.source_status && oa.outputs == ob.outputs &&
              a->digest() == b->digest() && ea.size() == eb.size());
        for (std::size_t n = 0; n < ea.size(); ++n)
            CHECK(encode_event(ea[n]).value.bytes == encode_event(eb[n]).value.bytes);
    };
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = {999999000};
    i.service.kind = ServiceKind::boot;
    i.service.id = 1;
    i.service.authority = 12;
    i.service.boot = 1;
    append(i);
    i.available = {999999100};
    i.service.kind = ServiceKind::calibration;
    i.service.id = 2;
    i.service.expected_boot = 1;
    i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
    append(i);
    append(emitter->snapshot());
    i.available = {1000000204};
    i.service.kind = ServiceKind::resume;
    i.service.id = 3;
    append(i);
    for (unsigned n = 0; n < 512; ++n) {
        append(emitter->append(generator.next().value));
        CHECK(tape.frames().size() == n + 1);
    }
    CHECK(blocked == 512 && tape.status() == Status::ok);
    const auto accepted = b->observation_event_sequence();
    Event bad{};
    bad.sequence = b->sequence() + 1;
    bad.available = {b->now().value + 1};
    bad.kind = EventKind::observation;
    bad.observation = *b->observation();
    bad.observation.stamp.identity.session = 2;
    const auto denied = b->apply(bad);
    CHECK(denied.status != Status::ok && b->observation_event_sequence() == accepted);
}
void runtime() {
    const ns::PublicId id{family(7), 0, {1000000000}};
    const auto c = native_protocol::profile();
    auto emitter = std::make_unique<ns::Emitter>(id);
    ns::Generator gen(id);
    auto runtime = std::make_unique<RecordedRuntime>(c);
    auto core = std::make_unique<SessionEngine>(c.account);
    std::vector<native_dataset::Frame> storage(ns::total);
    native_dataset::Tape tape(c.account.identity,
                              {c.native.bridge.tick_size, c.account.forecast.ttl}, storage);
    std::uint64_t sequence{}, observations{}, orders{};
    auto append = [&](SourceInput i) {
        i.sequence = ++sequence;
        const auto bytes = encode_source_input(i);
        CHECK(bytes);
        const auto input = decode_source_input(bytes.value.view());
        CHECK(input);
        const auto out = runtime->apply_observed(
            input.value, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) {
                observations += e.kind == EventKind::observation;
                orders += e.kind == EventKind::submit || e.kind == EventKind::fill;
                return core->apply(e);
            },
            tape);
        CHECK(out.source_status == Status::ok);
    };
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = {id.epoch.value - 1000};
    i.service.kind = ServiceKind::boot;
    i.service.id = 1;
    i.service.authority = 12;
    i.service.boot = 1;
    append(i);
    i.available = {id.epoch.value - 900};
    i.service.kind = ServiceKind::calibration;
    i.service.id = 2;
    i.service.expected_boot = 1;
    i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
    append(i);
    append(emitter->snapshot());
    i.available = {id.epoch.value + 204};
    i.service.kind = ServiceKind::resume;
    i.service.id = 3;
    append(i);
    for (unsigned n = 0; n < ns::total; ++n) {
        const auto q = gen.next();
        CHECK(q);
        append(emitter->append(q.value));
        if (tape.frames().size() != n + 1)
            throw std::runtime_error("runtime frames tick=" + std::to_string(n) +
                                     " frames=" + std::to_string(tape.frames().size()) +
                                     " observations=" + std::to_string(observations) + " tape=" +
                                     std::to_string(static_cast<unsigned>(tape.status())));
        const auto& seen = tape.frames().back().features.quote;
        CHECK(seen.bid.value == q.value.bid * 10000 && seen.ask.value == q.value.ask * 10000);
    }
    CHECK(observations == ns::total && orders == 0 && tape.status() == Status::ok);
    CHECK(!c.forecast.enabled);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group = argv[1];
        if (group == "config")
            config();
        else if (group == "random")
            random_test();
        else if (group == "public")
            public_cases();
        else if (group == "warmup")
            warm();
        else if (group == "null")
            model(0);
        else if (group == "persistent")
            model(1);
        else if (group == "weak")
            model(2);
        else if (group == "decay")
            model(3);
        else if (group == "inverted")
            model(4);
        else if (group == "volatility")
            model(5);
        else if (group == "gap")
            model(6);
        else if (group == "liquidity")
            model(7);
        else if (group == "liquidation")
            liquidation();
        else if (group == "bounds")
            bounds();
        else if (group == "replay")
            replay();
        else if (group == "codec")
            codec();
        else if (group == "native")
            native();
        else if (group == "runtime")
            runtime();
        else if (group == "observer")
            observer();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
