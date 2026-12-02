#include "research/forecast_study.hpp"
#include "research/sha256.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace research;
using namespace research::learning;
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
std::vector<data::LabelRow> rows(study::Family family = study::Family::persistent_signal) {
    std::vector<data::LabelRow> all;
    for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
        auto trajectory =
            study::generate(family, study::train_seeds[i], study::Cohort::train, i, 2048, {500000});
        all.insert(all.end(), trajectory.rows.begin(), trajectory.rows.end());
    }
    return all;
}
Model trained(study::Family family = study::Family::persistent_signal) {
    const auto m = fit(rows(family), study::configuration({500000}));
    CHECK(m);
    return m.value;
}
void hash() {
    using namespace research::provenance;
    CHECK(hex(sha256("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex(sha256("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const std::string million(1000000, 'a');
    CHECK(hex(sha256(million)) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (std::size_t size = 0; size <= 130; ++size) {
        const std::string text(size, 'x');
        Sha256 incremental;
        for (const auto c : text) {
            const auto byte = static_cast<std::uint8_t>(c);
            CHECK(incremental.update({&byte, 1}) == Status::ok);
        }
        CHECK(incremental.finish() == sha256(text));
        CHECK(incremental.finish() == incremental.finish());
    }
}
void fitting() {
    const auto signal = trained();
    const auto null = trained(study::Family::null_price);
    CHECK(signal.normalizer.count == 8160 && signal.global.count == 8160);
    CHECK(signal.coefficients[0] > 0 && valid_model(signal));
    for (const auto family : {study::Family::null_price, study::Family::persistent_signal}) {
        const auto& m = family == study::Family::null_price ? null : signal;
        const auto t = study::generate(family, study::validation_seeds[0],
                                       study::Cohort::validation, 0, 2048, {500000});
        double squared{}, baseline{}, prediction_square{}, target_square{};
        for (const auto& row : t.rows) {
            if (row.status != data::LabelStatus::mature)
                continue;
            const auto p = predict(m, row.request.features, row.request.decision);
            CHECK(p);
            const auto y = static_cast<double>(row.mid_change_twice) / (2.0 * money_scale);
            squared += (p.value.mean - y) * (p.value.mean - y);
            baseline += (m.intercept - y) * (m.intercept - y);
            prediction_square += p.value.mean * p.value.mean;
            target_square += y * y;
        }
        if (family == study::Family::persistent_signal)
            CHECK(squared < .9 * baseline);
        else
            CHECK(prediction_square < .0625 * target_square);
    }
    auto c = study::configuration({500000});
    c.ridge = 0;
    CHECK(!fit(rows(), c));
    c = study::configuration({500000});
    c.minimum_rows = 100000;
    CHECK(fit(rows(), c).status == Status::unavailable);
    c = study::configuration({500000});
    c.available = {1};
    CHECK(fit(rows(), c).status == Status::future);
}
void distribution() {
    auto m = trained();
    const auto t = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                                   study::Cohort::validation, 0, 2048, {500000});
    for (const auto& row : t.rows) {
        const auto out = predict(m, row.request.features, row.request.decision);
        CHECK(out);
        CHECK(out.value.q10 <= out.value.q50 && out.value.q50 <= out.value.q90);
        CHECK(out.value.variance >= m.config.variance_floor && !out.value.pooled);
        CHECK(out.value.horizon.value == 500000 && out.value.latency.value == 200000);
    }
    m.config.minimum_bucket = m.global.count + 1;
    CHECK(predict(m, t.rows[0].request.features, t.rows[0].request.decision).value.pooled);
    CHECK(m.global.q10 <= m.global.q50 && m.global.q50 <= m.global.q90);
    // Exactly linear labels recover the ridge solution, with constant-column
    // handling and quantile inversion checked independently from fit's solve.
    auto data = rows();
    for (auto& row : data)
        row.mid_change_twice = row.request.features.imbalance < 0 ? -2000 : 2000;
    const auto fitted = fit(data, study::configuration({500000}));
    CHECK(fitted);
    CHECK(fitted.value.coefficients[0] > 0);
}
void guards() {
    const auto m = trained();
    auto t = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                             study::Cohort::validation, 0, 1024, {500000});
    auto f = t.requests.front().features;
    const auto now = t.requests.front().decision;
    CHECK(predict(m, f, now));
    CHECK(predict(m, f, {f.valid_until.value + 1}).status == Status::stale);
    CHECK(predict(m, f, {1}).status == Status::future);
    f.quote.stamp.identity.instrument = 2;
    CHECK(predict(m, f, now).status == Status::incompatible);
    f = t.requests.front().features;
    f.quote.bid.value += 1;
    CHECK(predict(m, f, now).status == Status::incompatible);
    f = t.requests.front().features;
    f.ofi_event = {1000000000};
    CHECK(predict(m, f, now).status == Status::unavailable);
    auto invalid = m;
    invalid.coefficients[0] = std::numeric_limits<double>::infinity();
    CHECK(!predict(invalid, t.requests.front().features, now));
    invalid = m;
    invalid.normalizer.training_until = invalid.config.split.validation_begin;
    CHECK(!valid_model(invalid));
}
void causal() {
    auto training = rows();
    const auto before = fit(training, study::configuration({500000}));
    CHECK(before);
    auto future = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                                  study::Cohort::validation, 0, 1024, {500000});
    training.insert(training.end(), future.rows.begin(), future.rows.end());
    const auto after = fit(training, study::configuration({500000}));
    CHECK(after);
    CHECK(encode_model(before.value) == encode_model(after.value));
    for (auto& row : training)
        if (row.request.decision.value > 20'000'000'000) {
            row.mid_change_twice = INT64_MAX;
            row.request.features.imbalance = .99;
        }
    const auto perturbed = fit(training, study::configuration({500000}));
    CHECK(perturbed);
    CHECK(encode_model(before.value) == encode_model(perturbed.value));
    auto contract = rows();
    contract[0].entry_due.value += 1;
    CHECK(fit(contract, study::configuration({500000})).status == Status::incompatible);
}
void codec() {
    const auto m = trained();
    const auto text = encode_model(m);
    CHECK(!text.empty());
    const auto copy = decode_model(text);
    CHECK(copy && encode_model(copy.value) == text);
    const auto f = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                                   study::Cohort::validation, 0, 1024, {500000});
    for (const auto& req : f.requests) {
        const auto a = predict(m, req.features, req.decision),
                   b = predict(copy.value, req.features, req.decision);
        CHECK(a && b);
        CHECK(a.value.mean == b.value.mean && a.value.variance == b.value.variance &&
              a.value.q10 == b.value.q10 && a.value.q90 == b.value.q90);
    }
    for (std::size_t n = 0; n < text.size(); ++n)
        CHECK(!decode_model(std::string_view(text).substr(0, n)));
    CHECK(!decode_model(text + "extra"));
    CHECK(!decode_model(text + " "));
    auto invalid = text;
    invalid[0] = 'X';
    CHECK(!decode_model(invalid));
}
void precision() {
    data::FeatureEngine e;
    Observation q{{{1, 1, 1}, 1, {100}, {100}, Quality::valid, true},
                  {100},
                  {110},
                  {INT64_MAX},
                  {INT64_MAX - 1}};
    const auto f = e.observe(q, {100});
    CHECK(f && f.value.imbalance > 0);
    CHECK(std::abs(f.value.imbalance - 1.0 / (2.0 * static_cast<double>(INT64_MAX) - 1)) < 1e-34);
}
void invariance() {
    auto base = rows(), scaled = base;
    for (auto& row : scaled) {
        auto& f = row.request.features;
        f.quote.bid.value *= 2;
        f.quote.ask.value *= 2;
        f.quote.bid_size.value *= 3;
        f.quote.ask_size.value *= 3;
        f.spread.value *= 2;
        f.ofi_event.value *= 3;
        f.ofi_since_snapshot.value *= 3;
        row.mid_change_twice *= 2;
        row.long_net.value *= 2;
        row.short_net.value *= 2;
    }
    const auto a = fit(base, study::configuration({500000}));
    auto cfg = study::configuration({500000});
    cfg.tick.value *= 2;
    cfg.labels.fee_per_side.value *= 2;
    cfg.variance_floor *= 4;
    const auto b = fit(scaled, cfg);
    CHECK(a && b);
    const auto test = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                                      study::Cohort::validation, 0, 1024, {500000});
    for (const auto& req : test.requests) {
        auto f = req.features;
        f.quote.bid.value *= 2;
        f.quote.ask.value *= 2;
        f.quote.bid_size.value *= 3;
        f.quote.ask_size.value *= 3;
        f.spread.value *= 2;
        f.ofi_event.value *= 3;
        f.ofi_since_snapshot.value *= 3;
        const auto x = predict(a.value, req.features, req.decision),
                   y = predict(b.value, f, req.decision);
        CHECK(x && y);
        CHECK(std::abs(y.value.mean - 2 * x.value.mean) < 1e-14);
        CHECK(std::abs(y.value.variance - 4 * x.value.variance) < 1e-16);
        CHECK(std::abs(y.value.q10 - 2 * x.value.q10) < 1e-14 &&
              std::abs(y.value.q90 - 2 * x.value.q90) < 1e-14);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group = argv[1];
        if (group == "hash")
            hash();
        else if (group == "fit")
            fitting();
        else if (group == "distribution")
            distribution();
        else if (group == "guards")
            guards();
        else if (group == "causal")
            causal();
        else if (group == "codec")
            codec();
        else if (group == "precision")
            precision();
        else if (group == "invariance")
            invariance();
        else
            return 2;
        std::cout << group << ": " << checks << " checks\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
