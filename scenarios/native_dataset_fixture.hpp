#pragma once
#include "native_fixture.hpp"
#include "research/native_dataset.hpp"
#include "research/source_journal.hpp"
#include <stdexcept>
#include <vector>
namespace research::qualification {
inline SourceConfig native_data_config() {
    SourceConfig c{native_core_config(), native_composer_config(), {}, {}, {}};
    c.account.forecast.horizon = {2'000'000};
    c.account.forecast.ttl = {10'000'000};
    c.account.forecast.ambiguity = 0;
    c.account.order_latency = {1'000'000};
    return c;
}
inline data::LabelConfig native_label_config() {
    return {{1'000'000}, {2'000'000}, {0}, {2'000'000}, {1000}};
}
inline std::vector<SourceInput> native_data_inputs(std::size_t count = 512, bool reset = true,
                                                   Time epoch = {1'000'000'000}) {
    auto owner = std::make_unique<NativeFixture>(native_bridge_config().source, epoch);
    std::vector<SourceInput> inputs;
    auto push = [&](SourceInput i) {
        i.sequence = inputs.size() + 1;
        inputs.push_back(i);
    };
    SourceInput i{};
    i.kind = SourceKind::snapshot;
    i.available = {epoch.value + 105};
    i.observed = owner->latest();
    if (!owner->snapshot(i.snapshot))
        throw std::runtime_error("data snapshot");
    push(i);
    for (std::size_t n = 0; n < count; ++n) {
        const auto time = epoch.value + (static_cast<std::uint64_t>(n) + 1) * 1'000'000;
        const bool restart = reset && n == count / 2;
        if (restart) {
            i = {};
            i.kind = SourceKind::snapshot;
            i.available = {time + 104};
            i.observed = owner->latest();
            if (!owner->snapshot(i.snapshot))
                throw std::runtime_error("data restart");
            push(i);
        }
        i = {};
        i.kind = SourceKind::batch;
        i.available = {time + 105};
        i.publish = true;
        if (n == 0) {
            i.count = 1;
            i.events[0] = owner->consume();
        } else {
            const auto triangle = static_cast<std::int64_t>(n % 32 < 16 ? n % 32 : 31 - n % 32);
            const auto index = restart ? 1U : 0U;
            if (restart)
                i.events[0] = owner->consume();
            i.events[index] = owner->replace(true, 9999 + triangle, 600 + (n * 31) % 500, {time});
            i.events[index + 1] =
                owner->replace(false, 10001 + triangle, 200 + (n * 17) % 300, {time + 1});
            i.count = static_cast<std::uint16_t>(index + 2);
        }
        push(i);
    }
    return inputs;
}
struct NativeDataReplay final {
    SourceConfig config;
    std::vector<native_dataset::Frame> storage;
    native_dataset::Tape tape;
    std::unique_ptr<SessionEngine> core;
    std::unique_ptr<RecordedRuntime> runtime;
    std::vector<Event> events;
    explicit NativeDataReplay(SourceConfig c = native_data_config(), std::size_t capacity = 512)
        : config(c), storage(capacity),
          tape(c.account.identity, {c.native.bridge.tick_size, c.account.forecast.ttl}, storage),
          core(std::make_unique<SessionEngine>(c.account)),
          runtime(std::make_unique<RecordedRuntime>(c)) {}
    SourceOutcome append(const SourceInput& i) {
        return runtime->apply_observed(
            i, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) {
                events.push_back(e);
                return core->apply(e);
            },
            tape);
    }
};
struct NativeLabels final {
    std::vector<Observation> quotes;
    std::vector<data::LabelRequest> requests;
    std::vector<data::QuoteMetadata> workspace;
    std::vector<data::LabelRow> rows;
    explicit NativeLabels(std::size_t n) : quotes(n), requests(n), workspace(n), rows(n) {}
    Result<std::size_t> make(std::span<const native_dataset::Frame> frames, Time cutoff,
                             data::LabelConfig c = native_label_config()) {
        return native_dataset::labels(frames, c, cutoff, quotes, requests, workspace, rows);
    }
};
} // namespace research::qualification
