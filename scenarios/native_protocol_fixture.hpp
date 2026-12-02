#pragma once
#include "research/native_protocol.hpp"
#include <vector>
namespace research::qualification {
namespace np = research::native_protocol;
inline np::Digest protocol_hash(std::string_view s) {
    return research::provenance::sha256(s);
}
inline np::Binding protocol_binding() {
    return {
        protocol_hash("public-source-placeholder"), protocol_hash("public-generator-placeholder"),
        protocol_hash("public-evaluator-placeholder"), protocol_hash("public-runtime-placeholder"),
        protocol_hash("public-conformance-placeholder")};
}
inline std::vector<np::Record> protocol_records(bool no_candidate = false) {
    std::vector<np::Record> records;
    auto push = [&](np::Record r) {
        r.sequence = records.size() + 1;
        records.push_back(r);
    };
    np::Record r{};
    r.kind = np::Kind::activate;
    r.binding = protocol_binding();
    push(r);
    for (auto c : {np::Cohort::train, np::Cohort::validation, np::Cohort::reserved}) {
        if (no_candidate && c == np::Cohort::reserved)
            break;
        r = {};
        r.kind = np::Kind::begin;
        r.cohort = c;
        push(r);
        for (std::uint32_t f = 0; f < 8; ++f)
            if (np::mask(c) & (1U << f))
                for (std::uint32_t n = 0; n < np::per_family(c); ++n) {
                    r = {};
                    r.kind = np::Kind::issue;
                    r.cohort = c;
                    r.family = f;
                    r.ordinal = n;
                    push(r);
                    r.kind = np::Kind::complete_case;
                    r.artifact = protocol_hash("PUBLIC_PLACEHOLDER_NOT_MARKET " +
                                               std::to_string(static_cast<unsigned>(c)) + " " +
                                               std::to_string(f) + " " + std::to_string(n));
                    push(r);
                }
        if (c == np::Cohort::train)
            for (std::uint32_t n = 0; n < 3; ++n) {
                r = {};
                r.kind = np::Kind::issue_fit;
                r.ordinal = n;
                r.artifact = protocol_hash("public train data placeholder");
                push(r);
                r.kind = np::Kind::complete_fit;
                r.artifact = protocol_hash("public model placeholder " + std::to_string(n));
                push(r);
            }
        r = {};
        r.cohort = c;
        if (c == np::Cohort::train) {
            r.kind = np::Kind::finish_train;
            r.artifact = protocol_hash("public train data placeholder");
            r.secondary =
                np::model_bundle(r.artifact, {protocol_hash("public model placeholder 0"),
                                              protocol_hash("public model placeholder 1"),
                                              protocol_hash("public model placeholder 2")});
            r.fit_count = 3;
            r.trajectories = 12;
        } else if (c == np::Cohort::validation) {
            r.kind = np::Kind::select;
            r.artifact = protocol_hash("public selection placeholder");
            r.secondary = protocol_hash("public validation placeholder");
            r.candidate = no_candidate ? 0U : 4U;
            r.baseline = no_candidate ? 0U : 1U;
            r.trajectories = 40;
            r.evaluations = 520;
            r.exposure_gap_ppm = 10000;
        } else {
            r.kind = np::Kind::finish_reserved;
            r.artifact = protocol_hash("public results placeholder");
            r.secondary = protocol_hash("public metrics placeholder");
            r.trajectories = 128;
            r.evaluations = 384;
        }
        push(r);
    }
    return records;
}
} // namespace research::qualification
