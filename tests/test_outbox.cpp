#include "../scenarios/outbox_fixture.hpp"
#include "research/ingress.hpp"
#include <iostream>
namespace {
using namespace research;
using namespace research::qualification;
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Driver {
    SourceConfig config{outbox_config()};
    std::unique_ptr<SessionEngine> core{std::make_unique<SessionEngine>(config.account)};
    std::unique_ptr<RecordedRuntime> runtime{std::make_unique<RecordedRuntime>(config)};
    Time last{};
    SourceOutcome append(SourceInput i) {
        auto w = encode_source_input(i);
        CHECK(w);
        auto d = decode_source_input(w.value.view());
        CHECK(d);
        return runtime->apply(
            d.value, [&]() -> const SessionEngine& { return *core; },
            [&](const Event& e) { return core->apply(e); });
    }
    void prime() {
        last = prime_outbox(
            *runtime, [&]() -> const SessionEngine& { return *core; },
            [&](SourceInput i) { return append(i); });
    }
    SourceInput prepare() {
        return dispatch_prepare(*runtime, *core, {last.value + 1});
    }
    SourceInput result(Handoff outcome, Time checked, Time handed, Time now) {
        const auto* a = runtime->outbox().find(1);
        SourceInput i{};
        i.kind = SourceKind::dispatch;
        i.available = now;
        i.dispatch = {DispatchStage::result,
                      1,
                      12,
                      1,
                      DispatchKind::order,
                      1,
                      a->command.payload_hash,
                      a->account_sequence,
                      a->account_digest,
                      checked,
                      handed,
                      outcome,
                      Status::ok};
        return i;
    }
    SourceOutcome action(Event e, Time now) {
        SourceInput i{};
        i.kind = SourceKind::action;
        i.action = e;
        i.available = now;
        return append(i);
    }
};
void codec() {
    auto c = outbox_config();
    const auto w = encode_source_config(c);
    CHECK(w && w.value.size == 773);
    CHECK(decode_source_config(w.value.view()).value.service.require_outbox);
    c.service.required = false;
    CHECK(!valid_service_policy(c.service));
    SourceInput i{};
    i.kind = SourceKind::dispatch;
    i.sequence = 45;
    i.available = {100};
    i.dispatch = {
        DispatchStage::result, 5,         12, 2, DispatchKind::cancel, 9, 71, 72, 73, {99}, {100},
        Handoff::handed_off,   Status::ok};
    auto wire = encode_source_input(i);
    CHECK(wire && wire.value.size == 97);
    const auto d = decode_source_input(wire.value.view());
    CHECK(d && d.value.dispatch.payload_hash == 71 &&
          d.value.dispatch.kind == DispatchKind::cancel);
    for (std::size_t n = 0; n < wire.value.size; ++n)
        CHECK(!decode_source_input(wire.value.view().first(n)));
    for (auto offset : {21U, 46U, 95U, 96U}) {
        auto bad = wire.value;
        bad.bytes[offset] = std::byte{255};
        CHECK(!decode_source_input(bad.view()));
    }
    auto inbox = std::make_unique<BoundedInbox<2>>();
    CHECK(inbox->offer(i) == Status::unsupported);
}
void book() {
    auto b = std::make_unique<OutboxBook>();
    DispatchRecord r{DispatchStage::prepare, 1, 12, 1, DispatchKind::order, 1, 42, 3, 4};
    DispatchCommand c{};
    c.reference = 1;
    c.payload_hash = 42;
    c.order.id = 1;
    c.valid_until = {20};
    CHECK(b->prepare(r, c, Status::ok, {10}, 3, 4) == Status::ok);
    CHECK(b->possible_handoff(1));
    r.stage = DispatchStage::result;
    r.checked = {11};
    r.outcome = Handoff::not_sent;
    CHECK(b->finish(r, {12}, 1, 3, 4) == Status::ok);
    CHECK(!b->possible_handoff(1));
    CHECK(b->finish(r, {12}, 1, 3, 4) == Status::duplicate);
    r.id = 2;
    r.stage = DispatchStage::prepare;
    CHECK(b->prepare(r, c, Status::ok, {13}, 5, 6) == Status::ok);
    b->restart();
    CHECK(b->view().uncertain == 1 && b->view().not_sent == 1);
    CHECK(b->possible_handoff(1));
    r.id = 3;
    CHECK(b->prepare(r, c, Status::ok, {14}, 5, 6) == Status::wrong_state);
    b->settle_closed(1);
    CHECK(!b->possible_handoff(1) && b->view().closed == 2);
    auto fresh = std::make_unique<OutboxBook>();
    r.id = 1;
    CHECK(fresh->prepare(r, c, Status::ok, {10}, 3, 4) == Status::ok);
    r.stage = DispatchStage::result;
    r.account_sequence = 3;
    r.account_digest = 4;
    r.checked = {11};
    r.handoff = {21};
    r.outcome = Handoff::handed_off;
    CHECK(fresh->finish(r, {22}, 1, 3, 4) == Status::stale);
    CHECK(fresh->find(1)->late && fresh->view().handed_off == 1);
    auto inconsistent = std::make_unique<OutboxBook>();
    r.id = 1;
    CHECK(inconsistent->prepare(r, c, Status::ok, {10}, 3, 4) == Status::ok);
    r.checked = {11};
    r.handoff = {12};
    r.outcome = Handoff::not_sent;
    CHECK(inconsistent->finish(r, {13}, 1, 3, 4) == Status::unavailable);
    CHECK(inconsistent->view().uncertain == 1 && inconsistent->view().handed_off == 0);
    CHECK(inconsistent->possible_handoff(1));
}
void capacity() {
    auto b = std::make_unique<OutboxBook>();
    DispatchCommand c{};
    c.reference = 1;
    c.payload_hash = 42;
    c.order.id = 1;
    c.valid_until = {UINT64_MAX};
    DispatchRecord r{DispatchStage::prepare, 0, 12, 1, DispatchKind::order, 1, 42, 3, 4};
    for (std::uint64_t id = 1; id <= 16384; ++id) {
        r.id = id;
        r.stage = DispatchStage::prepare;
        r.checked = {id};
        r.handoff = {};
        CHECK(b->prepare(r, c, Status::ok, {id}, 3, 4) == Status::ok);
        r.stage = DispatchStage::result;
        CHECK(b->finish(r, {id}, 1, 3, 4) == Status::ok);
    }
    r.id = 16385;
    CHECK(b->prepare(r, c, Status::ok, {16385}, 3, 4) == Status::capacity);
    CHECK(b->view().attempts == 16384 && b->find(1) && b->find(16384));
    auto other = std::make_unique<OutboxBook>();
    r.id = 1;
    CHECK(other->prepare(r, c, Status::ok, {1}, 3, 4) == Status::ok);
    r.account_digest = 5;
    CHECK(other->finish(r, {16384}, 1, 3, 4) == Status::conflict);
    CHECK(other->view().uncertain == 1 && other->possible_handoff(1));
    Event fill{};
    fill.kind = EventKind::fill;
    fill.sequence = 10;
    fill.fill.order_id = 1;
    fill.fill.quantity = {1};
    fill.fill.price = {1};
    CHECK(other->observe(fill, Status::ok));
    CHECK(other->view().contradictions == 1);
    Event recon{};
    recon.kind = EventKind::account_reconciliation;
    recon.sequence = 11;
    CHECK(!other->observe(recon, Status::duplicate));
    CHECK(other->view().contradictions == 1);
    CHECK(!other->observe(recon, Status::ok));
    CHECK(other->view().contradictions == 0);
}
void flow() {
    Driver d;
    d.prime();
    CHECK(d.core->transmission_status(1, d.last) == Status::ok);
    CHECK(d.core->last_outcome().native_remaining.value == 0);
    const auto pending = d.core->account().pending_buy_cash;
    auto i = d.prepare();
    CHECK(d.append(i).source_status == Status::ok);
    CHECK(d.runtime->outbox().view().prepared == 1);
    const auto* a = d.runtime->outbox().find(1);
    CHECK(a->command.order.quantity.value == 4 && a->command.tif == DispatchTif::ioc);
    CHECK(a->command.limit.value == 100120020 && a->command.maximum_fee_per_asset.value == 1000);
    CHECK(a->account_sequence == d.core->sequence() && a->account_digest == d.core->digest());
    CHECK(d.append(d.result(Handoff::handed_off, {d.last.value + 2}, {d.last.value + 3},
                            {d.last.value + 4}))
              .source_status == Status::ok);
    CHECK(d.core->delivery(1)->transmitted && !d.core->delivery(1)->venue_confirmed);
    CHECK(d.core->account().pending_buy_cash == pending && d.core->account().position.value == 0);
    CHECK(d.runtime->outbox().view().handed_off == 1);
    auto boot = service_command(*d.runtime, ServiceKind::boot, {d.last.value + 5}, 2);
    CHECK(d.append(boot).source_status == Status::ok);
    CHECK(d.core->cancel(1) != nullptr && d.core->account().pending_buy.value == 4);
    auto cancel = dispatch_prepare(*d.runtime, *d.core, {d.last.value + 6}, DispatchKind::cancel);
    CHECK(d.append(cancel).source_status == Status::ok);
    const auto* ca = d.runtime->outbox().find(2);
    CHECK(ca->command.tif == DispatchTif::none && ca->command.order.id == 1);
    cancel.dispatch.stage = DispatchStage::result;
    cancel.available.value += 2;
    cancel.dispatch.checked = {d.last.value + 7};
    cancel.dispatch.handoff = {d.last.value + 8};
    cancel.dispatch.outcome = Handoff::handed_off;
    cancel.dispatch.account_sequence = ca->account_sequence;
    cancel.dispatch.account_digest = ca->account_digest;
    CHECK(d.append(cancel).source_status == Status::ok);
    CHECK(d.core->cancel(1)->transmitted && d.core->account().pending_buy.value == 4);
    Event fill{};
    fill.kind = EventKind::fill;
    fill.fill = {1,           1,      d.config.account.identity, {2},
                 {100020000}, {2000}, {d.last.value + 4},        {d.last.value + 9}};
    CHECK(d.action(fill, {d.last.value + 9}).source_status == Status::ok);
    CHECK(d.action(fill, {d.last.value + 10}).source_status == Status::duplicate);
    Event ack{};
    ack.kind = EventKind::cancel_accepted;
    ack.reference = 1;
    ack.exchange = {d.last.value + 8};
    CHECK(d.action(ack, {d.last.value + 11}).source_status == Status::ok);
    CHECK(d.core->account().position.value == 2 && d.core->account().pending_buy.value == 0);
    CHECK(d.core->account().cash.value == 99799958000 && d.core->account().fees.value == 2000);
    CHECK(d.runtime->outbox().view().contradictions == 0);
}
void stale() {
    Driver d;
    d.prime();
    const auto end = d.core->transmission_deadline(1).value;
    auto i = d.prepare();
    CHECK(d.append(i).source_status == Status::ok);
    auto result = d.result(Handoff::not_sent, {end.value + 1}, {}, {end.value + 2});
    result.dispatch.gate = Status::stale;
    CHECK(d.append(result).source_status == Status::ok);
    CHECK(d.runtime->outbox().view().not_sent == 1 && !d.core->delivery(1)->transmitted);
    CHECK(d.core->cancel(1) != nullptr && d.core->account().pending_buy.value == 4);
    auto close = result;
    close.dispatch.stage = DispatchStage::close;
    close.available.value += 1;
    CHECK(d.append(close).source_status == Status::ok);
    CHECK(d.core->account().pending_buy.value == 0 && d.core->account().position.value == 0);
    CHECK(d.core->order(1)->state == OrderState::closed && d.core->account().fees.value == 0);
    CHECK(d.append(close).source_status == Status::duplicate);
    Event forged{};
    forged.kind = EventKind::transmitted;
    forged.reference = 1;
    CHECK(d.action(forged, {close.available.value + 1}).source_status == Status::incompatible);
}
void uncertainty() {
    Driver d;
    d.prime();
    auto i = d.prepare();
    CHECK(d.append(i).source_status == Status::ok);
    auto boot = service_command(*d.runtime, ServiceKind::boot, {d.last.value + 2}, 2);
    CHECK(d.append(boot).source_status == Status::ok);
    CHECK(d.runtime->outbox().view().uncertain == 1 && d.core->account().pending_buy.value == 4);
    auto resume = service_command(*d.runtime, ServiceKind::resume, {d.last.value + 3}, 2);
    CHECK(d.append(resume).source_status == Status::unavailable);
    i.available = {d.last.value + 4};
    i.dispatch.boot = 2;
    i.dispatch.stage = DispatchStage::close;
    CHECK(d.append(i).source_status == Status::wrong_state);
    i.dispatch.stage = DispatchStage::resolve;
    i.dispatch.authority = 12;
    i.available.value += 1;
    CHECK(d.append(i).source_status == Status::incompatible);
    i.dispatch.authority = 9;
    i.available.value += 1;
    CHECK(d.append(i).source_status == Status::ok);
    CHECK(d.append(i).source_status == Status::duplicate);
    i.dispatch.stage = DispatchStage::close;
    i.dispatch.authority = 12;
    i.available.value += 1;
    CHECK(d.append(i).source_status == Status::ok);
    CHECK(d.core->account().pending_buy.value == 0 && d.runtime->outbox().view().closed == 1);
}
void ingress_failure() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir =
        std::filesystem::temp_directory_path() / ("outbox-failure-" + std::to_string(stamp));
    CHECK(std::filesystem::create_directory(dir));
    auto service = IngressService<2>::start(
        DurableRecordedRuntime::create(dir / "source", dir / "account", outbox_config()), 1, {100});
    unsigned calls{};
    bool stopped{};
    try {
        (void)service->dispatch(DispatchKind::order, 999, [&](const DispatchCommand&) {
            ++calls;
            return TransportResult{Handoff::not_sent, {}};
        });
    } catch (const JournalError& e) {
        stopped = e.failure() == JournalFailure::poisoned;
    }
    CHECK(stopped && calls == 0 && service->runtime().outbox().view().attempts == 0);
    SourceInput fill{};
    fill.kind = SourceKind::action;
    fill.action.kind = EventKind::fill;
    CHECK(service->offer(fill) == Status::wrong_state);
    service.reset();
    CHECK(std::filesystem::remove_all(dir) == 3);
}
void contradiction() {
    Driver d;
    d.prime();
    CHECK(d.append(d.prepare()).source_status == Status::ok);
    CHECK(d.append(d.result(Handoff::handed_off, {d.last.value + 2}, {d.last.value + 2},
                            {d.last.value + 3}))
              .source_status == Status::ok);
    Event fill{};
    fill.kind = EventKind::fill;
    fill.fill = {1,           1,      d.config.account.identity, {1},
                 {100120021}, {1001}, {d.last.value + 3},        {d.last.value + 4}};
    CHECK(d.action(fill, {d.last.value + 4}).source_status == Status::ok);
    CHECK(d.core->account().position.value == 1 && d.core->account().fees.value == 1001);
    CHECK(d.runtime->outbox().view().contradictions == 1);
    CHECK(d.runtime->service().phase == ServicePhase::suspended);
    CHECK(d.core->account().pending_buy.value == 3);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g = argv[1];
        if (g == "codec")
            codec();
        else if (g == "book")
            book();
        else if (g == "capacity")
            capacity();
        else if (g == "flow")
            flow();
        else if (g == "stale")
            stale();
        else if (g == "uncertainty")
            uncertainty();
        else if (g == "ingress_failure")
            ingress_failure();
        else if (g == "contradiction")
            contradiction();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
