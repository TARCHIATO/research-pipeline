#include "../scenarios/paired_fixture.hpp"
#include "research/source_report.hpp"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>
namespace {
using namespace research;
using namespace research::qualification;
std::uint64_t checks{};
void need(bool b, const std::string& s) {
    ++checks;
    if (!b)
        throw std::runtime_error(s);
}
struct Case {
    UnitTransform scale{};
};
const std::array<const char*, 45> labels{{"kind",
                                          "sequence",
                                          "time_ns",
                                          "decision_id",
                                          "target",
                                          "state",
                                          "reason",
                                          "suggested",
                                          "native_status",
                                          "native_remaining",
                                          "position",
                                          "cash_micro",
                                          "fees_micro",
                                          "financing_micro",
                                          "pending_buy",
                                          "pending_sell",
                                          "pending_buy_cash",
                                          "pending_sell_cash",
                                          "pending_buy_fees",
                                          "pending_sell_fees",
                                          "fill_count",
                                          "corrections",
                                          "cash_postings",
                                          "parent_id",
                                          "parent_executed",
                                          "parent_live",
                                          "parent_escrow",
                                          "parent_on_time",
                                          "parent_phase",
                                          "grant_time",
                                          "generated_cancels",
                                          "unresolved_cancels",
                                          "unconfirmed_orders",
                                          "cash_gap",
                                          "short_gap",
                                          "initial_gap",
                                          "maintenance_gap",
                                          "minimum_equity",
                                          "equity",
                                          "order_id",
                                          "quantity",
                                          "bid_micro",
                                          "ask_micro",
                                          "bid_size",
                                          "ask_size"}};
const std::array<const char*, 6> float_labels{
    {"sigma_annual", "sigma_absolute", "rate", "mean_density", "asset_mass", "integrated_mass"}};
struct Row {
    std::array<std::int64_t, 45> raw{}, norm{};
    std::array<double, 6> floats{}, normalized{};
};
bool qty_field(std::size_t i) {
    return i == 4 || i == 7 || i == 9 || i == 10 || i == 14 || i == 15 || (i >= 24 && i <= 27) ||
           i == 34 || i == 40 || i == 43 || i == 44;
}
bool money_field(std::size_t i) {
    return (i >= 11 && i <= 13) || (i >= 16 && i <= 19) || i == 33 || (i >= 35 && i <= 38);
}
std::int64_t undo(std::int64_t x, Rational s) {
    const auto out = exact_scale(x, {s.denominator, s.numerator});
    need(static_cast<bool>(out), "Nonrepresentable normalized amount");
    return out.value;
}
struct Experiment {
    SourceConfig cfg;
    UnitTransform scale;
    std::filesystem::path dir;
    std::unique_ptr<SessionEngine> memory;
    std::unique_ptr<DurableSession> durable;
    std::unique_ptr<SourceJournal> input;
    std::unique_ptr<NativeComposer<>> native;
    std::unique_ptr<PairedOwner> owner;
    std::vector<Row> rows;
    std::uint64_t inputs{}, order_id{}, fill_id{};
    bool trace{true};
    explicit Experiment(SourceConfig c, UnitTransform s, const std::filesystem::path& d,
                        bool persist)
        : cfg(c), scale(s), dir(d), memory(std::make_unique<SessionEngine>(cfg.account)),
          native(std::make_unique<NativeComposer<>>(cfg.native)),
          owner(std::make_unique<PairedOwner>(cfg, scale)) {
        std::filesystem::create_directories(dir);
        rows.reserve(128);
        const auto encoded = encode_source_config(cfg);
        need(static_cast<bool>(encoded), "Config codec");
        std::ofstream config(dir / "config.bin", std::ios::binary);
        config.write(reinterpret_cast<const char*>(encoded.value.bytes.data()),
                     static_cast<std::streamsize>(encoded.value.size));
        if (persist) {
            input = SourceJournal::create(dir / "source.wal", cfg);
            durable = DurableSession::create(dir / "account.wal", cfg.account);
            memory.reset();
        }
    }
    const SessionEngine& core() const {
        return durable ? durable->engine() : *memory;
    }
    void log(SourceInput& i) {
        i.sequence = ++inputs;
        if (input)
            input->append(i);
    }
    void action(Event e) {
        SourceInput i{};
        i.kind = SourceKind::action;
        i.available = e.available;
        i.action = e;
        log(i);
        e.sequence = core().sequence() + 1;
        (void)emit(e);
    }
    EventOutcome emit(const Event& e) {
        const auto out = durable ? durable->append(e).outcome : memory->apply(e);
        need(out.consumed && out.status == Status::ok,
             "Paired event rejected kind " + std::to_string(static_cast<unsigned>(e.kind)) +
                 " status " + std::to_string(static_cast<unsigned>(out.status)));
        if (trace) {
            const auto& a = out.account;
            const auto& p = out.parent;
            Row r{};
            r.raw = {static_cast<std::int64_t>(e.kind),
                     static_cast<std::int64_t>(out.sequence),
                     static_cast<std::int64_t>(e.available.value),
                     static_cast<std::int64_t>(out.decision.id),
                     out.decision.target.value,
                     static_cast<std::int64_t>(out.permission.state),
                     static_cast<std::int64_t>(out.permission.reason),
                     out.suggested_delta.value,
                     static_cast<std::int64_t>(out.native.status),
                     out.native_remaining.value,
                     a.position.value,
                     a.cash.value,
                     a.fees.value,
                     a.financing.value,
                     a.pending_buy.value,
                     a.pending_sell.value,
                     a.pending_buy_cash.value,
                     a.pending_sell_cash.value,
                     a.pending_buy_fees.value,
                     a.pending_sell_fees.value,
                     static_cast<std::int64_t>(a.fill_count),
                     static_cast<std::int64_t>(a.correction_count),
                     static_cast<std::int64_t>(a.cash_posting_count),
                     static_cast<std::int64_t>(p.mandate.id),
                     p.executed.value,
                     p.live.value,
                     p.escrow.value,
                     p.on_time.value,
                     static_cast<std::int64_t>(p.phase),
                     static_cast<std::int64_t>(core().native_grant_time().value),
                     static_cast<std::int64_t>(out.generated_cancels),
                     static_cast<std::int64_t>(out.unresolved_cancels),
                     static_cast<std::int64_t>(out.unconfirmed_orders),
                     out.capital.cash_gap.value,
                     out.capital.short_gap.value,
                     out.capital.initial_gap.value,
                     out.capital.maintenance_gap.value,
                     out.capital.minimum_equity.value,
                     out.equity.value,
                     static_cast<std::int64_t>(e.kind == EventKind::submit ? e.order.id
                                               : e.kind == EventKind::fill ? e.fill.order_id
                                                                           : e.reference),
                     e.kind == EventKind::submit ? e.order.quantity.value
                     : e.kind == EventKind::fill ? e.fill.quantity.value
                                                 : 0,
                     e.kind == EventKind::observation ? e.observation.bid.value : 0,
                     e.kind == EventKind::observation ? e.observation.ask.value : 0,
                     e.kind == EventKind::observation ? e.observation.bid_size.value : 0,
                     e.kind == EventKind::observation ? e.observation.ask_size.value : 0};
            for (std::size_t j = 0; j < r.raw.size(); ++j)
                r.norm[j] =
                    (j == 41 || j == 42)
                        ? undo(r.raw[j], {scale.money.numerator * scale.quantity.denominator,
                                          scale.money.denominator * scale.quantity.numerator})
                    : qty_field(j)   ? undo(r.raw[j], scale.quantity)
                    : money_field(j) ? undo(r.raw[j], scale.money)
                                     : r.raw[j];
            rows.push_back(r);
        }
        return out;
    }
    void analytics(const NativePublication& p) {
        if (!trace)
            return;
        Row r{};
        r.raw[0] = 100;
        r.raw[1] = static_cast<std::int64_t>(core().sequence());
        r.raw[2] = static_cast<std::int64_t>(core().last_outcome().decision.basis.available.value);
        r.norm = r.raw;
        std::array<double, 256> economic{};
        const auto mass = dimensional::convert_density(
            native->m2().density().rho, economic, cfg.native.units.tick, cfg.native.units.lot, 1);
        need(static_cast<bool>(mass), "Density integral");
        const auto& f = native->m2().features();
        const auto density =
            dimensional::depth_densities(f.bid_depth, f.ask_depth, cfg.native.units.tick,
                                         cfg.native.units.lot, cfg.native.units.window_ticks);
        need(static_cast<bool>(density), "Depth density");
        r.floats = {p.sigma_annual,
                    p.sigma_absolute,
                    p.rate,
                    (density.value.bid.value + density.value.ask.value) * .5,
                    mass.value.asset_mass,
                    mass.value.integrated_asset_mass};
        const double a = static_cast<double>(scale.money.numerator) /
                         static_cast<double>(scale.money.denominator),
                     b = static_cast<double>(scale.quantity.numerator) /
                         static_cast<double>(scale.quantity.denominator);
        r.normalized = {r.floats[0],     r.floats[1] * b / a,
                        r.floats[2] / b, r.floats[3] * a / b / b,
                        r.floats[4] / b, r.floats[5] / b};
        need(std::abs(r.normalized[4] - 1120.0) < .003 || std::abs(r.normalized[4] - 192.0) < .003,
             "Conservative mass");
        rows.push_back(r);
    }
    void run(bool parent) {
        const auto sink = [&](const Event& e) { return emit(e); };
        NativeSnapshot<64> snapshot;
        need(owner->snapshot(snapshot), "Owner snapshot");
        SourceInput initial{};
        initial.kind = SourceKind::snapshot;
        initial.available = {1'000'000'005};
        initial.observed = owner->latest();
        initial.snapshot = snapshot;
        log(initial);
        need(native->bootstrap_checked(snapshot, owner->latest(), initial.available, core(),
                                       sink) == Status::ok,
             "Initial native bootstrap");
        constexpr auto start = macro_scale_bridge::kWarmupTicks - 1,
                       frames = macro_scale_bridge::kWarmupTicks + 8;
        const auto active_start = UINT64_C(1'000'000'000) + start * 1'000'000;
        if (parent) {
            Event e{};
            e.kind = EventKind::parent_start;
            e.available = initial.available;
            e.parent = {42,        8,    cfg.account.identity,
                        Side::buy, {36}, {active_start + 8'500'000'000},
                        false};
            const auto transformed = rescale_event(e, scale);
            need(static_cast<bool>(transformed), "Parent scale");
            action(transformed.value);
        }
        std::uint64_t last{};
        Quantity held{};
        Price base_bid{}, base_ask{};
        Side held_side = Side::buy;
        trace = false;
        for (std::size_t i = 0; i < frames; ++i) {
            const auto now =
                UINT64_C(1'000'000'000) +
                (i < start ? i * 1'000'000 : start * 1'000'000 + (i - start) * 1'000'000'000);
            last = now;
            const auto active = i >= start ? i - start : 0;
            const auto offset = static_cast<std::int64_t>((i / 100) % 5);
            Event base{};
            base.kind = EventKind::observation;
            base.observation.bid = {99'980'000 + offset * 20'000};
            base.observation.ask = {100'020'000 + offset * 20'000};
            base.observation.bid_size = {1024};
            base.observation.ask_size = {96};
            if (i >= start && active >= 3 && active <= 5) {
                base.observation.bid_size = {96};
                base.observation.ask_size = {1024};
            }
            if (i >= start && active >= 6 && active <= 7) {
                base.observation.bid_size = {96};
                base.observation.ask_size = {96};
            }
            base_bid = base.observation.bid;
            base_ask = base.observation.ask;
            const auto transformed = rescale_event(base, scale);
            need(static_cast<bool>(transformed), "Quote scale");
            std::array<core::InterpretationEvent, 2> events{};
            std::size_t count = 1;
            if (i == 0)
                events[0] = owner->consume();
            else {
                count = 2;
                events[0] = owner->replace(true, transformed.value.observation.bid,
                                           transformed.value.observation.bid_size, {now});
                events[1] = owner->replace(false, transformed.value.observation.ask,
                                           transformed.value.observation.ask_size, {now + 1});
            }
            ++inputs;
            if (input) {
                SourceInput batch{};
                batch.sequence = inputs;
                batch.available = {now + 5};
                batch.kind = SourceKind::batch;
                batch.publish = true;
                batch.count = static_cast<std::uint16_t>(count);
                for (std::size_t j = 0; j < count; ++j)
                    batch.events[j] = events[j];
                input->append(batch);
            }
            trace = i >= start;
            for (std::size_t j = 0; j < count; ++j)
                need(native->ingest_checked(events[j], {now + 5}, core(), sink) == Status::ok,
                     "Native ingest");
            const auto p = native->publish(core(), sink, {now + 5});
            need(p.outcome.status == Status::ok, "Native publication");
            if (i < start) {
                need(core().account().fill_count == 0 &&
                         core().last_outcome().suggested_delta.value == 0,
                     "Warmup cannot trade");
                continue;
            }
            need(p.macro_ready, "READY after full native warmup");
            analytics(p);
            const auto delta = core().last_outcome().suggested_delta.value;
            if (delta == 0)
                continue;
            held_side = delta > 0 ? Side::buy : Side::sell;
            const auto base_quantity = undo(delta > 0 ? delta : -delta, scale.quantity);
            Event e{};
            e.kind = EventKind::submit;
            e.available = {now + 6};
            e.order = {++order_id,           core().last_outcome().decision.id,
                       cfg.account.identity, held_side,
                       {base_quantity},      e.available,
                       parent ? 42U : 0U};
            auto scaled = rescale_event(e, scale);
            need(static_cast<bool>(scaled), "Order scale");
            action(scaled.value);
            if (i + 1 == frames) {
                held = {base_quantity};
                continue;
            }
            e = {};
            e.kind = EventKind::fill;
            e.available = {now + 9};
            e.fill = {++fill_id,
                      order_id,
                      cfg.account.identity,
                      {base_quantity},
                      held_side == Side::buy ? base_ask : base_bid,
                      {base_quantity * 1600},
                      {now + 8},
                      e.available};
            scaled = rescale_event(e, scale);
            need(static_cast<bool>(scaled), "Fill scale");
            action(scaled.value);
        }
        need(held.value > 0, "Final authorized child must remain in flight");
        SourceInput timer{};
        timer.kind = SourceKind::timer;
        timer.available = {last + 20'000'006};
        log(timer);
        const auto stopped = native->timer(core(), sink, timer.available);
        need(stopped.outcome.unresolved_cancels == 1, "Source expiry cancellation");
        const auto late = parent ? held.value : 4;
        Event e{};
        e.kind = EventKind::fill;
        e.available = {timer.available.value + 1};
        e.fill = {++fill_id,
                  order_id,
                  cfg.account.identity,
                  {late},
                  held_side == Side::buy ? base_ask : base_bid,
                  {late * 1600},
                  {last + 8},
                  e.available};
        auto scaled = rescale_event(e, scale);
        need(static_cast<bool>(scaled), "Late fill scale");
        action(scaled.value);
        e = {};
        e.kind = EventKind::cancel_accepted;
        e.available = {timer.available.value + 2};
        e.reference = stopped.outcome.cancel_id;
        e.exchange = timer.available;
        action(e);
        need(core().account().pending_buy.value == 0 && core().account().pending_sell.value == 0,
             "All residual commitments accounted");
        if (parent)
            need(core().parent().phase == ParentPhase::completed &&
                     undo(core().parent().executed.value, scale.quantity) == 36,
                 "Parent economic completion");
        std::ofstream result(dir / "account.json");
        source_report(result, inputs, core());
        std::ofstream csv(dir / "trace.csv");
        csv << std::setprecision(17);
        for (const auto* label : labels)
            csv << "raw_" << label << ',';
        for (const auto* label : labels)
            csv << "norm_" << label << ',';
        for (const auto* label : float_labels)
            csv << "raw_" << label << ',';
        for (std::size_t j = 0; j < float_labels.size(); ++j)
            csv << "norm_" << float_labels[j] << (j + 1 == float_labels.size() ? '\n' : ',');
        for (const auto& row : rows) {
            for (auto v : row.raw)
                csv << v << ',';
            for (auto v : row.norm)
                csv << v << ',';
            for (auto v : row.floats)
                csv << v << ',';
            for (std::size_t j = 0; j < row.normalized.size(); ++j)
                csv << row.normalized[j] << (j + 1 == row.normalized.size() ? '\n' : ',');
        }
    }
};
std::vector<Case> plans(const std::string& size) {
    std::vector<Case> v{{}};
    if (size == "compact") {
        v.push_back({{{1, 4}, {4, 1}, 2, 2}});
        return v;
    }
    if (size == "quick") {
        for (auto c : {Case{{{4, 1}, {1, 1}}}, Case{{{1, 4}, {1, 1}}}, Case{{{1, 1}, {4, 1}}},
                       Case{{{1, 1}, {1, 4}}}, Case{{{4, 1}, {1, 4}}}, Case{{{1, 1}, {1, 1}, 2, 1}},
                       Case{{{1, 1}, {1, 1}, 1, 2}}})
            v.push_back(c);
        return v;
    }
    if (size != "full")
        throw std::invalid_argument("Expected quick, compact or full");
    for (auto a : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
        for (auto b : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (auto t : {1U, 2U})
                for (auto l : {1U, 2U}) {
                    if (a.numerator == 1 && a.denominator == 1 && b.numerator == 1 &&
                        b.denominator == 1 && t == 1 && l == 1)
                        continue;
                    v.push_back({{a, b, t, l}});
                }
    return v;
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc < 4 || argc > 5)
            return 2;
        const bool parent = std::string(argv[1]) == "parent";
        need(parent || std::string(argv[1]) == "directional", "Mode");
        const std::filesystem::path out(argv[2]);
        need(!std::filesystem::exists(out), "Output must be new");
        std::filesystem::create_directories(out);
        const auto cases = plans(argv[3]);
        const bool persistent = argc == 5 && std::string(argv[4]) == "durable";
        std::vector<Row> reference;
        std::ofstream manifest(out / "cases.csv");
        manifest << "case,money_n,money_d,quantity_n,quantity_d,tick_divisor,lot_divisor,rows\n";
        double maximum_error{};
        for (std::size_t i = 0; i < cases.size(); ++i) {
            const auto scale = cases[i].scale;
            const auto converted = rescale_source_config(paired_config(parent), scale, 101 + i);
            need(static_cast<bool>(converted), "Configuration scale");
            const auto name = "case_" + std::to_string(i);
            Experiment experiment(converted.value, scale, out / name, persistent);
            experiment.run(parent);
            if (i == 0)
                reference = experiment.rows;
            else {
                need(experiment.rows.size() == reference.size(),
                     "Different action count in " + name);
                for (std::size_t r = 0; r < reference.size(); ++r) {
                    for (std::size_t j = 0; j < labels.size(); ++j)
                        need(experiment.rows[r].norm[j] == reference[r].norm[j],
                             name + " row " + std::to_string(r) + " integer " + labels[j] +
                                 " got " + std::to_string(experiment.rows[r].norm[j]) +
                                 " expected " + std::to_string(reference[r].norm[j]));
                    for (std::size_t j = 0; j < float_labels.size(); ++j) {
                        const auto a = experiment.rows[r].normalized[j],
                                   b = reference[r].normalized[j];
                        const auto error =
                            std::abs(a - b) / std::max({1e-12, std::abs(a), std::abs(b)});
                        maximum_error = std::max(maximum_error, error);
                        need(std::abs(a - b) <= 1e-10 + (j >= 4 ? 2e-6 : 1e-7) *
                                                            std::max(std::abs(a), std::abs(b)),
                             name + " floating " + float_labels[j]);
                    }
                }
            }
            manifest << name << ',' << scale.money.numerator << ',' << scale.money.denominator
                     << ',' << scale.quantity.numerator << ',' << scale.quantity.denominator << ','
                     << scale.tick_divisor << ',' << scale.lot_divisor << ','
                     << experiment.rows.size() << '\n';
        }
        std::ofstream report(out / "report.json");
        report << std::setprecision(17) << "{\n  \"source_hash\":\"" << source_hash
               << "\",\n  \"mode\":\"" << (parent ? "parent" : "directional")
               << "\",\n  \"cases\":" << cases.size()
               << ",\n  \"rows_per_case\":" << reference.size()
               << ",\n  \"integer_equality\":true,\n  \"maximum_relative_float_error\":"
               << maximum_error << ",\n  \"checks\":" << checks << "\n}\n";
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
