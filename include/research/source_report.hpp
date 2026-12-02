#pragma once
#include "research/build.hpp"
#include "research/source_journal.hpp"
#include <ostream>
namespace research {
inline void source_report(std::ostream& out, std::uint64_t inputs, const SessionEngine& core) {
    const auto& a = core.account();
    const auto p = core.parent();
    out << "{\n  \"source_hash\":\"" << source_hash << "\",\n  \"build_contract_hash\":\""
        << build_contract_hash << "\",\n  \"source_schema\":" << source_schema
        << ",\n  \"account_schema\":" << event_schema_version << ",\n  \"inputs\":" << inputs
        << ",\n  \"events\":" << core.sequence() << ",\n  \"digest\":" << core.digest()
        << ",\n  \"cash_micro\":" << a.cash.value << ",\n  \"position\":" << a.position.value
        << ",\n  \"fees_micro\":" << a.fees.value << ",\n  \"fills\":" << a.fill_count
        << ",\n  \"pending_buy\":" << a.pending_buy.value
        << ",\n  \"pending_sell\":" << a.pending_sell.value
        << ",\n  \"unresolved_cancels\":" << core.last_outcome().unresolved_cancels
        << ",\n  \"parent_id\":" << p.mandate.id << ",\n  \"parent_executed\":" << p.executed.value
        << ",\n  \"parent_phase\":" << static_cast<unsigned>(p.phase)
        << ",\n  \"deadline_met\":" << (p.deadline_met ? "true" : "false")
        << ",\n  \"market_session\":" << core.market_identity().session
        << ",\n  \"market_generation\":" << core.market_identity().generation
        << ",\n  \"epoch_id\":" << core.epoch().request.id
        << ",\n  \"epoch_phase\":" << static_cast<unsigned>(core.epoch().phase) << "\n}\n";
}
inline void service_report(std::ostream& out, std::uint64_t inputs, const SessionEngine& core,
                           const ServiceView& view) {
    out << "{\n  \"account\": ";
    source_report(out, inputs, core);
    const auto& c = view.calibration;
    out << ",  \"service\":{\n    \"boot\":" << view.boot << ",\n    \"command\":" << view.command
        << ",\n    \"phase\":" << static_cast<unsigned>(view.phase)
        << ",\n    \"reason\":" << static_cast<unsigned>(view.reason)
        << ",\n    \"source_domain\":" << c.source_domain
        << ",\n    \"local_domain\":" << c.local_domain
        << ",\n    \"calibration_revision\":" << c.revision
        << ",\n    \"offset_ns\":" << c.offset_ns
        << ",\n    \"uncertainty_ns\":" << c.uncertainty.value
        << ",\n    \"calibration_from_ns\":" << c.valid_from.value
        << ",\n    \"calibration_until_ns\":" << c.valid_until.value
        << ",\n    \"fence_ns\":" << view.fence.value
        << ",\n    \"snapshot_time_ns\":" << view.snapshot_time.value
        << ",\n    \"snapshot\":" << (view.snapshot ? "true" : "false") << "\n  }\n}\n";
}
} // namespace research
namespace research {
inline void outbox_report(std::ostream& out, const DurableRecordedRuntime& r) {
    out << "{\n  \"runtime\":";
    service_report(out, r.input_sequence(), r.engine(), r.service());
    const auto b = r.outbox().view();
    out << ",  \"outbox\":{\"attempts\":" << b.attempts << ",\"prepared\":" << b.prepared
        << ",\"blocked\":" << b.blocked << ",\"not_sent\":" << b.not_sent
        << ",\"handed_off\":" << b.handed_off << ",\"uncertain\":" << b.uncertain
        << ",\"observed\":" << b.observed << ",\"closed\":" << b.closed
        << ",\"contradictions\":" << b.contradictions << "}\n}\n";
}
} // namespace research
namespace research {
inline void g1_report(std::ostream& out, const DurableRecordedRuntime& r) {
    out << "{\n\"recorded\":";
    outbox_report(out, r);
    const auto a = r.recorded_admission(r.engine().now());
    const auto& s = a.account;
    out << ",\"safety\":{\"time_ns\":" << s.evaluated.value << ",\"causes\":" << s.causes
        << ",\"soft_until_ns\":" << s.soft_until.value
        << ",\"hold_until_ns\":" << s.hold_until.value
        << ",\"dependency_until_ns\":" << s.dependency_until.value
        << ",\"increase_until_ns\":" << a.increase_until.value
        << ",\"reduce_until_ns\":" << a.reduce_until.value
        << ",\"position_low\":" << s.exposure.minimum.value
        << ",\"position_high\":" << s.exposure.maximum.value
        << ",\"hold_reductions\":" << (s.hold_reductions ? "true" : "false")
        << ",\"intent_increase\":" << (a.intent.may_increase ? "true" : "false")
        << ",\"intent_reduce\":" << (a.intent.may_reduce ? "true" : "false") << "}\n}\n";
}
} // namespace research
