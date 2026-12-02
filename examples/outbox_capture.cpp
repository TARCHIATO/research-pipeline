#include "../scenarios/outbox_fixture.hpp"
#include "research/ingress.hpp"
#include "research/source_report.hpp"
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <unistd.h>
namespace {
using namespace research;
using namespace research::qualification;
void save(const std::filesystem::path& dir, const DurableRecordedRuntime& r) {
    std::ofstream out(dir / "full.json");
    outbox_report(out, r);
}
void mock_handoff(const std::filesystem::path& dir, const DispatchCommand& c, Time at) {
    // Simulated transport only. fsync makes the crash window independently observable.
    const std::string line =
        std::to_string(c.attempt) + "," + std::to_string(static_cast<unsigned>(c.kind)) + "," +
        std::to_string(c.reference) + "," + std::to_string(c.payload_hash) + "," +
        std::to_string(c.order.id) + "," + std::to_string(c.order.quantity.value) + "," +
        std::to_string(c.limit.value) + "," + std::to_string(c.maximum_fee_per_asset.value) + "," +
        std::to_string(static_cast<unsigned>(c.tif)) + "," + std::to_string(c.valid_until.value) +
        "," + std::to_string(at.value) + "\n";
    const auto path = dir / "mock_transport.csv";
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
    insist(fd >= 0, "Mock transport open");
    const auto n = ::write(fd, line.data(), line.size());
    const bool good = n >= 0 && static_cast<std::size_t>(n) == line.size() && ::fsync(fd) == 0;
    const int closed = ::close(fd);
    insist(good && closed == 0, "Mock transport receipt");
}
SourceOutcome action(DurableRecordedRuntime& r, Event e, Time now) {
    SourceInput i{};
    i.kind = SourceKind::action;
    i.available = now;
    i.action = e;
    return r.append(i);
}
void finish(const std::filesystem::path& dir, DurableRecordedRuntime& r, Time now) {
    auto fault = service_command(r, ServiceKind::fault, now, r.service().boot);
    fault.service.reason = Status::stale;
    insist(r.append(fault).source_status == Status::ok, "Suspend for cancellation");
    insist(r.engine().cancel(1) != nullptr, "Child cancellation exists");
    OutboxDispatcher d(r);
    std::uint64_t ticks = now.value;
    auto result = d.send(
        DispatchKind::cancel, 1, [&] { return Time{++ticks}; },
        [](DispatchKind) { return Status::ok; },
        [&](const DispatchCommand& c) {
            insist(c.tif == DispatchTif::none && c.order.id == 1, "Cancel command");
            mock_handoff(dir, c, {ticks});
            return TransportResult{Handoff::handed_off, {ticks}};
        });
    insist(result.called && result.status == Status::ok, "Cancellation while suspended");
    Event fill{};
    fill.kind = EventKind::fill;
    fill.fill = {1, 1, r.config().account.identity, {2}, {100020000}, {2000}, now, {++ticks}};
    insist(action(r, fill, {ticks}).source_status == Status::ok, "Late fill accounted");
    insist(action(r, fill, {++ticks}).source_status == Status::duplicate,
           "Duplicate fill idempotent");
    Event ack{};
    ack.kind = EventKind::cancel_accepted;
    ack.reference = 1;
    ack.exchange = now;
    insist(action(r, ack, {++ticks}).source_status == Status::ok, "Venue cancellation ack");
    insist(r.engine().account().cash.value == 99'799'958'000 &&
               r.engine().account().position.value == 2 &&
               r.engine().account().fees.value == 2000 &&
               r.engine().account().pending_buy.value == 0,
           "Final financial conservation");
    insist(r.outbox().view().contradictions == 0, "No fabricated transport contradictions");
}
void drain_service(const std::filesystem::path& dir, std::unique_ptr<IngressService<4>> service,
                   bool pre_stop = false) {
    const auto origin = service->runtime().engine().now();
    SourceInput fill{};
    fill.kind = SourceKind::action;
    fill.action.kind = EventKind::fill;
    fill.action.fill = {1,      1,           service->runtime().config().account.identity,
                        {2},    {100020000}, {2000},
                        origin, origin};
    insist(service->offer(fill) == Status::ok, "Ingress late fill queued");
    SourceInput ack{};
    ack.kind = SourceKind::action;
    ack.action.kind = EventKind::cancel_accepted;
    ack.action.reference = 1;
    ack.action.exchange = origin;
    if (pre_stop)
        service->request_stop();
    unsigned calls{};
    service->run([&](const DispatchCommand& c) {
        ++calls;
        insist(c.kind == DispatchKind::cancel, "Shutdown only sends cancellation");
        const auto sampled = service->logical_time(service->raw_now());
        insist(static_cast<bool>(sampled), "Transport monotone time");
        const auto at = sampled.value;
        mock_handoff(dir, c, at);
        if (!pre_stop) {
            ack.action.exchange = at;
            insist(service->offer(ack) == Status::ok, "Mock venue ack after handoff");
            service->request_stop();
        }
        return TransportResult{Handoff::handed_off, at};
    });
    const auto& core = service->runtime().engine();
    insist(calls == 1 && core.account().position.value == 2 &&
               core.account().cash.value == 99799958000 &&
               core.account().pending_buy.value == (pre_stop ? 2 : 0) &&
               core.last_outcome().unresolved_cancels == (pre_stop ? 1U : 0U) &&
               service->depth() == 0,
           "Ingress shutdown drains accepted facts and sends one cancel");
    save(dir, service->runtime());
}
void capture(const std::filesystem::path& dir, bool parent, const std::string& scenario) {
    insist(std::filesystem::create_directory(dir), "New outbox output directory required");
    auto r = DurableRecordedRuntime::create(dir / "full.source", dir / "full.account",
                                            outbox_config(parent));
    const auto last = prime_outbox(
        *r, [&]() -> const SessionEngine& { return r->engine(); },
        [&](SourceInput i) { return r->append(i); }, parent);
    std::ofstream(dir / "scenario.txt") << scenario << '\n';
    save(dir, *r);
    OutboxDispatcher driver(*r);
    const auto deadline = r->engine().transmission_deadline(1).value;
    std::uint64_t ticks = last.value, reads{};
    const auto clock = [&] {
        ++reads;
        if (reads == 2 && scenario == "crash_before")
            std::_Exit(70);
        if (reads == 2 && scenario == "stale")
            ticks = deadline.value;
        return Time{++ticks};
    };
    auto result = driver.send(
        DispatchKind::order, 1, clock, [](DispatchKind) { return Status::ok; },
        [&](const DispatchCommand& c) {
            insist(c.order.quantity.value == 4 && c.tif == DispatchTif::ioc &&
                       c.limit.value == 100120020,
                   "IOC immutable payload");
            if (scenario == "not_sent")
                return TransportResult{Handoff::not_sent, {}};
            if (scenario == "exception")
                throw std::runtime_error("Mock uncertain handoff");
            if (scenario == "late")
                ticks = c.valid_until.value + 1;
            mock_handoff(dir, c, {ticks});
            if (scenario == "crash_after")
                std::_Exit(71);
            return TransportResult{Handoff::handed_off, {ticks}};
        });
    if (scenario == "stale" || scenario == "exception") {
        insist((scenario == "stale" && !result.called && r->outbox().view().not_sent == 1) ||
                   (scenario == "exception" && result.called && r->outbox().view().uncertain == 1),
               "No speculative resend");
        if (scenario == "exception")
            insist(driver.resolve(1, Handoff::not_sent, {++ticks}).source_status == Status::ok,
                   "Authoritative mock negative proof");
        insist(driver.close(1, {++ticks}).source_status == Status::ok, "Unsent closure");
        insist(r->engine().account().cash.value == 100'000'000'000 &&
                   r->engine().account().pending_buy.value == 0 &&
                   r->engine().account().position.value == 0,
               "Unsent has no fabricated financial effects");
    } else {
        if (scenario == "not_sent") {
            insist(result.called && result.status == Status::ok && r->outbox().view().not_sent == 1,
                   "Definite no handoff");
            result = driver.send(
                DispatchKind::order, 1, [&] { return Time{++ticks}; },
                [](DispatchKind) { return Status::ok; },
                [&](const DispatchCommand& c) {
                    mock_handoff(dir, c, {ticks});
                    return TransportResult{Handoff::handed_off, {ticks}};
                });
        }
        insist(result.called &&
                   (result.status == Status::ok ||
                    (scenario == "late" && result.late && result.status == Status::stale)),
               "Handoff result");
        insist(r->engine().delivery(1)->transmitted && r->engine().account().pending_buy.value == 4,
               "Handoff retains reservation");
        if (scenario == "ingress_stop") {
            const Time origin{r->engine().now().value + 1000};
            drain_service(dir, IngressService<4>::start(std::move(r), 2, origin), true);
            return;
        }
        finish(dir, *r, {++ticks});
    }
    save(dir, *r);
}
void recover(const std::filesystem::path& dir) {
    auto r = DurableRecordedRuntime::open(dir / "full.source", dir / "full.account");
    insist(r->outbox().view().prepared == 1 && r->engine().account().pending_buy.value == 4,
           "Replay incomplete attempt");
    const Time origin{r->engine().now().value + 1000};
    auto service = IngressService<4>::start(std::move(r), 2, origin);
    insist(service->runtime().outbox().view().uncertain == 1 &&
               service->runtime().engine().cancel(1),
           "Restart preserves uncertain reservation");
    const bool sent = std::filesystem::exists(dir / "mock_transport.csv");
    insist(service->reconcile_handoff(1, sent ? Handoff::handed_off : Handoff::not_sent, {0})
                   .source_status == Status::ok,
           "Resolve from durable mock evidence");
    if (sent)
        drain_service(dir, std::move(service));
    else {
        insist(service->close_unsent(1, {1}).source_status == Status::ok, "Close proven unsent");
        insist(service->runtime().outbox().view().closed == 1 &&
                   service->runtime().engine().account().pending_buy.value == 0,
               "No unresolved attempts or reservation");
        save(dir, service->runtime());
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 5 && std::string(argv[1]) == "capture")
            capture(argv[2], std::string(argv[3]) == "parent", argv[4]);
        else if (argc == 3 && std::string(argv[1]) == "recover")
            recover(argv[2]);
        else
            return 2;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
