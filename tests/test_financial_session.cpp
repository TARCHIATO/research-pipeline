#include "../scenarios/accounting_scenario.hpp"
#include "research/journal.hpp"
#include "research/session.hpp"
#include <csignal>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
namespace {
using namespace research;
unsigned checks{};
void check(bool x, const char* expr, int line) {
    ++checks;
    if (!x)
        throw std::runtime_error(std::string(expr) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
void flow() {
    const auto events = qualification::accounting_events();
    CHECK(events.size() == 27);
    auto engine = std::make_unique<SessionEngine>(qualification::accounting_config());
    for (const auto& e : events) {
        const auto o = engine->apply(e);
        if (o.status != Status::ok)
            throw std::runtime_error("Scenario failed at event " + std::to_string(e.sequence) +
                                     " status " + std::to_string(static_cast<unsigned>(o.status)));
        CHECK(o.consumed);
        if (e.sequence == 5)
            CHECK(o.account.cash.value == -200'012'000 && o.account.position.value == 12);
        if (e.sequence == 7)
            CHECK(o.account.position.value == 8 && o.account.pending_buy.value == 4 &&
                  o.reconciliation_required && !o.permission.may_increase);
        if (e.sequence == 10)
            CHECK(o.account.pending_buy.value == 0 && o.unresolved_cancels == 0 &&
                  o.reconciliation_required);
        if (e.sequence == 12)
            CHECK(!o.reconciliation_required && o.permission.may_increase &&
                  o.account.cash.value == 207'991'985);
        if (e.sequence == 18)
            CHECK(o.capital.short_gap.value == 4 && !o.permission.may_increase &&
                  o.suggested_delta.value == 4);
        if (e.sequence == 23)
            CHECK(o.account.position.value == 0 && !o.capital.breached);
    }
    const auto& a = engine->account();
    CHECK(a.cash.value == 1'007'975'978 && a.position.value == 0 && a.fees.value == 24000 &&
          a.financing.value == 22);
    CHECK(a.fill_count == 3 && a.correction_count == 1 && a.cash_posting_count == 4 &&
          engine->borrow_revision() == 1);
    // A previously unseen fill inside reconciled coverage is still booked,
    // then suspends decisions because it contradicts the coverage assertion.
    Event late{};
    late.sequence = 28;
    late.available = qualification::second(204);
    late.kind = EventKind::fill;
    late.fill = {4,
                 1,
                 {1, 1, 1},
                 {1},
                 {100 * money_scale},
                 {1000},
                 qualification::second(148),
                 late.available};
    const auto booked = engine->apply(late);
    CHECK(booked.status == Status::ok && booked.account.position.value == 1 &&
          booked.reconciliation_required && !booked.permission.may_increase);
}
void reconcile_gates() {
    const auto events = qualification::accounting_events();
    auto engine = std::make_unique<SessionEngine>(qualification::accounting_config());
    for (std::size_t n = 0; n < 7; ++n)
        CHECK(engine->apply(events[n]).status == Status::ok);
    Event early = events[11];
    early.sequence = 8;
    early.available = qualification::second(141);
    early.reconciliation.available = early.available;
    early.reconciliation.through_exchange = qualification::second(140);
    CHECK(engine->apply(early).status == Status::unavailable);
    // Rebuild the accepted prefix; rejection is causal and has its own receipt.
    engine = std::make_unique<SessionEngine>(qualification::accounting_config());
    for (std::size_t n = 0; n < 11; ++n)
        CHECK(engine->apply(events[n]).status == Status::ok);
    auto wrong = events[11];
    wrong.reconciliation.cash.value++;
    CHECK(engine->apply(wrong).status == Status::conflict);
    auto good = events[11];
    good.sequence = 13;
    good.available = qualification::second(153);
    good.reconciliation.available = good.available;
    CHECK(engine->apply(good).status == Status::ok &&
          !engine->last_outcome().reconciliation_required);
    Event rediff = good;
    rediff.sequence = 14;
    rediff.available = qualification::second(154);
    CHECK(engine->apply(rediff).status == Status::duplicate);
}
void capital_sizing() {
    auto c = qualification::accounting_config();
    c.capital.max_cash_debt = {0};
    c.capital.max_short = {0};
    c.capital.initial_margin_ppm = 1'000'000;
    auto engine = std::make_unique<SessionEngine>(c);
    auto e = qualification::accounting_events()[0];
    const auto first = engine->apply(e);
    CHECK(first.status == Status::ok && first.suggested_delta.value == 9);
    Event send{};
    send.sequence = 2;
    send.available = qualification::second(101);
    send.kind = EventKind::submit;
    send.order = {1, first.decision.id, {1, 1, 1}, Side::buy, {10}, send.available};
    CHECK(engine->apply(send).status == Status::infeasible &&
          engine->account().pending_buy.value == 0);
    send.sequence = 3;
    send.available = qualification::second(102);
    send.order.sent = send.available;
    send.order.quantity = {9};
    CHECK(engine->apply(send).status == Status::ok &&
          engine->account().pending_buy_cash.value == 900'045'000);
    Event fill{};
    fill.sequence = 4;
    fill.available = qualification::second(103);
    fill.kind = EventKind::fill;
    fill.fill = {1,
                 1,
                 {1, 1, 1},
                 {9},
                 {120 * money_scale},
                 {9000},
                 qualification::second(102),
                 fill.available};
    const auto shock = engine->apply(fill);
    CHECK(shock.status == Status::ok && shock.account.cash.value == -80'009'000 &&
          shock.capital.breached && !shock.permission.may_increase);
    // No short locate: a sell signal at flat generates no impossible child.
    engine = std::make_unique<SessionEngine>(c);
    e.observation.bid_size = {100};
    e.observation.ask_size = {1000};
    CHECK(engine->apply(e).suggested_delta.value == 0);
}
void io_failure() {
    auto pattern =
        (std::filesystem::temp_directory_path() / "pipeline-accounting-io-XXXXXX").string();
    const auto* unique = ::mkdtemp(pattern.data());
    CHECK(unique != nullptr);
    const std::filesystem::path root{unique};
    const auto events = qualification::accounting_events();
    auto reference =
        DurableSession::create(root / "prefix.journal", qualification::accounting_config());
    for (std::size_t n = 0; n < 6; ++n)
        CHECK(reference->append(events[n]).committed);
    reference.reset();
    const auto prefix_size = std::filesystem::file_size(root / "prefix.journal");
    const auto child = ::fork();
    CHECK(child >= 0);
    if (child == 0) {
        try {
            auto writer = DurableSession::create(root / "limited.journal",
                                                 qualification::accounting_config());
            for (std::size_t n = 0; n < 6; ++n)
                if (!writer->append(events[n]).committed)
                    ::_exit(2);
            const auto frame = encode_event(events[6]);
            if (!frame)
                ::_exit(3);
            struct rlimit limit{};
            if (::getrlimit(RLIMIT_FSIZE, &limit) != 0)
                ::_exit(4);
            limit.rlim_cur = static_cast<rlim_t>(prefix_size + (frame.value.size + 24) / 2);
            if (::signal(SIGXFSZ, SIG_IGN) == SIG_ERR || ::setrlimit(RLIMIT_FSIZE, &limit) != 0)
                ::_exit(5);
            bool failed = false;
            try {
                const auto ignored = writer->append(events[6]);
                (void)ignored;
            } catch (const JournalError& e) {
                failed = e.failure() == JournalFailure::io;
            }
            if (!failed || writer->engine().sequence() != 6 ||
                writer->engine().account().correction_count != 0)
                ::_exit(6);
            try {
                const auto ignored = writer->append(events[6]);
                (void)ignored;
                ::_exit(7);
            } catch (const JournalError& e) {
                if (e.failure() != JournalFailure::poisoned)
                    ::_exit(8);
            }
            ::_exit(74);
        } catch (...) {
            ::_exit(9);
        }
    }
    int status{};
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 74);
    const auto size = std::filesystem::file_size(root / "limited.journal");
    CHECK(size >= prefix_size);
    if (size > prefix_size) {
        bool rejected = false;
        try {
            auto reader = DurableSession::open(root / "limited.journal");
        } catch (const JournalError& e) {
            rejected = e.failure() == JournalFailure::truncated;
        }
        CHECK(rejected);
    }
    auto recovered =
        DurableSession::open(root / "limited.journal", TailPolicy::truncate_incomplete);
    CHECK(recovered->engine().sequence() == 6 &&
          recovered->engine().account().position.value == 12 &&
          recovered->engine().account().correction_count == 0);
    for (std::size_t n = 6; n < events.size(); ++n)
        CHECK(recovered->append(events[n]).committed);
    CHECK(recovered->engine().account().cash.value == 1'007'975'978 &&
          recovered->engine().account().correction_count == 1);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("Expected flow reconcile capital");
        const std::string group = argv[1];
        if (group == "flow")
            flow();
        else if (group == "reconcile")
            reconcile_gates();
        else if (group == "io")
            io_failure();
        else if (group == "capital")
            capital_sizing();
        else
            throw std::invalid_argument("Unknown group");
        std::cout << group << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
