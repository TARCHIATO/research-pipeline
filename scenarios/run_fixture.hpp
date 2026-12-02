#pragma once
#include "design_fixture.hpp"
#include "research/native_run.hpp"
namespace research::qualification::run {
namespace nr = native_run;
namespace nd = native_design;
using Sink = void (*)(void*, const nr::Event&, std::string_view);
inline void event(nr::Machine& m, nr::Event e, std::string_view bytes = {}, Sink sink = nullptr,
                  void* context = nullptr) {
    e.sequence = m.state().sequence + 1;
    if (m.apply(e, bytes) != Status::ok)
        throw std::runtime_error("public run fixture transition");
    if (sink)
        sink(context, e, bytes);
}
inline void simple(nr::Machine& m, nr::Kind kind, nr::Digest artifact = {}, Sink sink = nullptr,
                   void* context = nullptr) {
    nr::Event e{};
    e.kind = kind;
    e.artifact = artifact;
    event(m, e, {}, sink, context);
}
inline void pair(nr::Machine& m, nr::Case c, std::string_view bytes, Sink sink = nullptr,
                 void* context = nullptr) {
    nr::Event e{};
    e.kind = nr::Kind::issue;
    e.id = c;
    event(m, e, {}, sink, context);
    e.kind = nr::Kind::complete;
    e.artifact = provenance::sha256(bytes);
    e.bytes = bytes.size();
    event(m, e, bytes, sink, context);
}
// Fabricated scalar controls; no actual fit, reserved key or economic evaluation.
inline void rehearse(nr::Machine& m, Sink sink = nullptr, void* context = nullptr,
                     bool stop = false) {
    simple(m, nr::Kind::begin, {}, sink, context);
    for (unsigned f = 0; f < 3; ++f)
        for (unsigned n = 0; n < 4; ++n) {
            auto bytes = "PUBLIC_SCALAR_TRAIN062 " + std::to_string(f) + " " + std::to_string(n);
            pair(m, {nd::Cohort::train, f, n, 0}, bytes, sink, context);
        }
    simple(m, nr::Kind::seal_train, m.training_bundle(), sink, context);
    for (unsigned slot = 0; slot < 3; ++slot) {
        nr::Event e{};
        e.kind = nr::Kind::issue_fit;
        e.slot = slot;
        e.artifact = m.state().training;
        event(m, e, {}, sink, context);
        const auto model = design::model(slot);
        e.kind = nr::Kind::complete_fit;
        e.artifact = provenance::sha256(model.artifact());
        e.bytes = model.artifact().size();
        event(m, e, model.artifact(), sink, context);
    }
    simple(m, nr::Kind::validation, m.model_bundle(), sink, context);
    auto grid = design::grid();
    for (unsigned id = 1; id <= 13; ++id)
        for (auto metric : grid[id - 1]) {
            if (stop && id >= 4 && id <= 12)
                metric.simple_return = -.01;
            nr::Case c{nd::Cohort::validation, metric.family, metric.ordinal, id};
            const auto bytes = nr::encode_metric(c, metric);
            pair(m, c, bytes, sink, context);
        }
    const auto selected = m.selection();
    nr::Event e{};
    e.kind = nr::Kind::select;
    e.candidate = selected.candidate;
    e.baseline = selected.baseline;
    e.artifact = m.selection_digest();
    event(m, e, {}, sink, context);
    if (!selected.candidate)
        return;
    simple(m, nr::Kind::reserved, {}, sink, context);
    for (unsigned f = 0; f < 8; ++f)
        for (unsigned n = 0; n < 16; ++n)
            for (auto id : {selected.candidate, selected.baseline, 13U}) {
                auto rows =
                    design::rows(nd::Cohort::reserved, id, id == selected.candidate ? .03 : .01,
                                 id == selected.candidate ? .02 : .04);
                const nr::Case c{nd::Cohort::reserved, f, n, id};
                const auto bytes = nr::encode_metric(c, rows[f * 16 + n]);
                pair(m, c, bytes, sink, context);
            }
    simple(m, nr::Kind::finish, m.result_digest(), sink, context);
}
inline void drain(nr::Session& s) {
    for (unsigned i = 0; i < native_scenario::total; ++i)
        if (!s.next())
            throw std::runtime_error("public run source ended early");
    if (s.next())
        throw std::runtime_error("public run extra quote");
}
} // namespace research::qualification::run
