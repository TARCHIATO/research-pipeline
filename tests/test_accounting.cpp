#include "research/capital.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
namespace {
using namespace research;
unsigned checks{};
void check(bool x, const char* expr, int line) {
    ++checks;
    if (!x)
        throw std::runtime_error(std::string(expr) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
constexpr Identity identity{1, 1, 1};
OrderRequest order(std::uint64_t id = 1, Side side = Side::buy, std::int64_t qty = 10) {
    return {id, 1, identity, side, {qty}, {100}};
}
Fill trade(std::int64_t qty = 10) {
    return {1, 1, identity, {qty}, {100 * money_scale}, {qty * 1000}, {110}, {120}};
}
void corrections() {
    Ledger<8, 16> ledger(identity, {10'000 * money_scale});
    CHECK(ledger.submit(order(), {101 * money_scale}, {1000}) == Status::ok);
    CHECK(ledger.account().pending_buy_cash.value == 1010 * money_scale);
    CHECK(ledger.apply(trade()) == Status::ok);
    CHECK(ledger.account().cash.value == 8'999'990'000 && ledger.account().pending_buy.value == 0);
    FillCorrection correction{1, 1, 0, 7, identity, {4}, {99 * money_scale}, {4000}, {130}};
    CHECK(ledger.correct(correction, 7) == Status::ok);
    CHECK(ledger.account().cash.value == 9'603'996'000 && ledger.account().position.value == 4 &&
          ledger.account().fees.value == 4000);
    CHECK(ledger.order(1)->state == OrderState::reconciliation_required &&
          ledger.account().pending_buy.value == 6);
    CHECK(ledger.account().pending_buy_cash.value == 606 * money_scale &&
          ledger.account().pending_buy_fees.value == 6000);
    CHECK(ledger.correct(correction, 7) == Status::duplicate && ledger.fill(1)->revision == 1);
    CHECK(ledger.apply(trade()) == Status::duplicate && ledger.account().position.value == 4);
    auto bad = correction;
    bad.id = 2;
    CHECK(ledger.correct(bad, 7) == Status::conflict &&
          ledger.account().cash.value == 9'603'996'000);
    bad.expected_revision = 1;
    bad.quantity = {11};
    CHECK(ledger.correct(bad, 7) == Status::overfill);
    bad = correction;
    bad.source_id = 8;
    CHECK(ledger.correct(bad, 7) == Status::invalid);
    FillCorrection bust{2, 1, 1, 7, identity, {0}, {0}, {0}, {140}};
    CHECK(ledger.correct(bust, 7) == Status::ok);
    CHECK(ledger.account().cash.value == 10'000 * money_scale &&
          ledger.account().position.value == 0 && ledger.account().fees.value == 0);
    CHECK(ledger.account().pending_buy.value == 10 && ledger.account().correction_count == 2);
    OrderClosure close{1, 9, 1, identity, {0}, {150}, {160}};
    CHECK(ledger.close(close, 9) == Status::ok && ledger.account().pending_buy.value == 0 &&
          ledger.account().buy_price_ceiling.value == 0);
    CHECK(ledger.close(close, 9) == Status::duplicate &&
          ledger.order(1)->state == OrderState::closed);
    auto late = trade(1);
    late.id = 2;
    late.exchange = {145};
    late.available = {170};
    CHECK(ledger.apply(late) == Status::ok && ledger.account().position.value == 1 &&
          ledger.account().pending_buy.value == 0);
    Ledger<4, 8> shorted(identity, {1000 * money_scale});
    CHECK(shorted.submit(order(1, Side::sell, 10)) == Status::ok &&
          shorted.apply(trade()) == Status::ok);
    correction = {1, 1, 0, 7, identity, {4}, {101 * money_scale}, {4000}, {130}};
    CHECK(shorted.correct(correction, 7) == Status::ok);
    CHECK(shorted.account().cash.value == 1'403'996'000 && shorted.account().position.value == -4);
    const auto saved = shorted.account();
    correction.id = 2;
    correction.expected_revision = 1;
    correction.price = {std::numeric_limits<std::int64_t>::max()};
    CHECK(shorted.correct(correction, 7) == Status::overflow &&
          shorted.account().cash == saved.cash && shorted.fill(1)->revision == 1);
}
void cash() {
    Ledger<4, 16> ledger(identity, {1000 * money_scale});
    CashPosting p{1,   8,     0,    identity, CashKind::debit_interest, {10 * money_scale},
                  {0}, {100}, {110}};
    CHECK(ledger.post_cash(p, 8) == Status::ok && ledger.account().cash.value == 990 * money_scale);
    CHECK(ledger.post_cash(p, 8) == Status::duplicate && ledger.account().cash_posting_count == 1);
    auto overlap = p;
    overlap.id = 2;
    overlap.period_begin = {50};
    overlap.period_end = {150};
    overlap.available = {160};
    CHECK(ledger.post_cash(overlap, 8) == Status::conflict &&
          ledger.account().cash_posting_count == 1);
    p = {2, 8, 0, identity, CashKind::credit_interest, {2 * money_scale}, {0}, {100}, {120}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    p = {3, 8, 0, identity, CashKind::stock_borrow, {3 * money_scale}, {0}, {100}, {130}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    p = {4, 8, 1, identity, CashKind::financing_adjustment, {-4 * money_scale}, {0}, {100}, {140}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    CHECK(ledger.account().cash.value == 993 * money_scale &&
          ledger.account().financing.value == 7 * money_scale && ledger.account().fees.value == 0);
    CHECK(ledger.account().debit_interest.value == 10 * money_scale &&
          ledger.account().credit_interest.value == 2 * money_scale &&
          ledger.account().stock_borrow.value == 3 * money_scale);
    p.id = 5;
    p.reference_id = 999;
    CHECK(ledger.post_cash(p, 8) == Status::invalid);
    p.reference_id = 1;
    p.source_id = 9;
    CHECK(ledger.post_cash(p, 8) == Status::invalid);
    Ledger<2, 1> bounded(identity, {1000 * money_scale});
    p = {1, 8, 0, identity, CashKind::debit_interest, {1}, {0}, {100}, {110}};
    CHECK(bounded.post_cash(p, 8) == Status::ok);
    p.id = 2;
    p.period_begin = {100};
    p.period_end = {200};
    p.available = {210};
    CHECK(bounded.post_cash(p, 8) == Status::capacity && bounded.account().cash_posting_count == 1);
    p = {5, 8, 0, identity, CashKind::debit_interest, {1}, {300}, {400}, {500}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    p = {6, 8, 0, identity, CashKind::debit_interest, {1}, {100}, {200}, {510}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    p = {7, 8, 0, identity, CashKind::debit_interest, {1}, {200}, {300}, {520}};
    CHECK(ledger.post_cash(p, 8) == Status::ok);
    p = {8, 8, 0, identity, CashKind::debit_interest, {1}, {150}, {250}, {530}};
    CHECK(ledger.post_cash(p, 8) == Status::conflict);
}
void accrual() {
    CHECK(accrued_cash_charge({5}, 1'000'000'000, {1}, {2}).value.value == 2);
    CHECK(accrued_cash_charge({7}, 1'000'000'000, {1}, {2}).value.value == 4);
    CHECK(!accrued_cash_charge({1}, 1'000'000'001, {1}, {2}));
    CHECK(!accrued_cash_charge({1}, 1, {3}, {2}));
    CHECK(!accrued_cash_charge({-1}, 1, {1}, {2}));
    for (std::int64_t p = 0; p <= 100; ++p)
        for (std::uint32_t rate : {0U, 123'456'789U, 500'000'000U, 1'000'000'000U})
            for (std::uint64_t elapsed = 0; elapsed <= 10; ++elapsed) {
                const auto numerator = static_cast<std::uint64_t>(p) * rate * elapsed,
                           denominator = UINT64_C(10'000'000'000);
                auto expected = numerator / denominator;
                const auto rem = numerator % denominator;
                if (rem * 2 > denominator || (rem * 2 == denominator && expected % 2 != 0))
                    ++expected;
                const auto result = accrued_cash_charge({p}, rate, {elapsed}, {10});
                CHECK(result && result.value.value == static_cast<std::int64_t>(expected));
            }
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto time = std::numeric_limits<std::uint64_t>::max();
    CHECK(accrued_cash_charge({max}, 1'000'000'000, {time}, {time}).value.value == max);
    CHECK(accrued_cash_charge({max}, 500'000'000, {time}, {time}).value.value ==
          4'611'686'018'427'387'904);
    CashAccrual fragmented({10});
    for (unsigned i = 0; i < 10; ++i)
        CHECK(fragmented.add({1}, 1'000'000'000, {1}) == Status::ok);
    CHECK(fragmented.rounded_total().value.value == 1); // ten rounded zeroes would undercharge
    CHECK(fragmented.add({1}, 1, {1}) == Status::invalid && fragmented.elapsed().value == 10);
    CashAccrual varying({10});
    CHECK(varying.add({3}, 1'000'000'000, {3}) == Status::ok);
    CHECK(varying.add({7}, 500'000'000, {7}) == Status::ok);
    CHECK(varying.rounded_total().value.value == 3); // exact 0.9 + 2.45 = 3.35
}
void capital() {
    const CapitalConfig c{true, {0}, {0}, 1'000'000, 500'000, 0, 10};
    Account a{};
    a.cash = {1000 * money_scale};
    CHECK(!evaluate_capital(a, {99 * money_scale}, {100 * money_scale}, c).breached);
    const auto reserve = reserve_proposal(a, Side::buy, {10}, {100 * money_scale}, {1000});
    CHECK(reserve);
    const auto state = evaluate_capital(reserve.value, {99 * money_scale}, {100 * money_scale}, c);
    CHECK(state.cash_gap.value == 10'000 && state.initial_gap.value == 10'010'000 &&
          !admissible_capital(evaluate_capital(a, {99 * money_scale}, {100 * money_scale}, c),
                              state, false));
    const auto short_order = reserve_proposal(a, Side::sell, {1}, {99 * money_scale}, {1000});
    CHECK(short_order);
    CHECK(evaluate_capital(short_order.value, {99 * money_scale}, {100 * money_scale}, c)
              .short_gap.value == 1);
    a.position = {-5};
    a.cash = {600 * money_scale};
    const auto before = evaluate_capital(a, {99 * money_scale}, {100 * money_scale}, c);
    CHECK(before.breached && before.short_gap.value == 5);
    const auto cover = reserve_proposal(a, Side::buy, {5}, {100 * money_scale}, {1000});
    CHECK(cover);
    CHECK(admissible_capital(
        before, evaluate_capital(cover.value, {99 * money_scale}, {100 * money_scale}, c), true));
    CHECK(stressed_price({100 * money_scale}, 10'000, Side::buy).value.value == 101 * money_scale);
    CHECK(stressed_price({100 * money_scale}, 10'000, Side::sell).value.value == 99 * money_scale);
    Account mixed{};
    mixed.cash = {175 * money_scale};
    mixed.position = {-1};
    auto cheap = reserve_proposal(mixed, Side::buy, {1}, {20 * money_scale}, {0});
    CHECK(cheap);
    auto expensive = reserve_proposal(cheap.value, Side::buy, {1}, {200 * money_scale}, {0});
    CHECK(expensive);
    const CapitalConfig margin{true, {2}, {1000 * money_scale}, 500'000, 500'000, 0, 0};
    const auto conservative =
        evaluate_capital(expensive.value, {100 * money_scale}, {100 * money_scale}, margin);
    std::int64_t exact_worst{};
    for (int cheap_fill = 0; cheap_fill <= 1; ++cheap_fill)
        for (int costly_fill = 0; costly_fill <= 1; ++costly_fill) {
            const auto q = -1 + cheap_fill + costly_fill;
            const std::int64_t equity =
                (175 - 20 * cheap_fill - 200 * costly_fill + 100 * q) * money_scale;
            const std::int64_t gap =
                std::max<std::int64_t>(0, 50 * std::abs(q) * money_scale - equity);
            exact_worst = std::max(exact_worst, gap);
            CHECK(conservative.initial_gap.value >= gap);
        }
    CHECK(exact_worst == 25 * money_scale && conservative.initial_gap.value == 175 * money_scale);
    const auto repriced =
        evaluate_capital(cheap.value, {150 * money_scale}, {150 * money_scale}, margin);
    CHECK(repriced.buy_cash_bound.value == 150 * money_scale);
}
void combinations() {
    for (std::int64_t pos = -2; pos <= 2; ++pos)
        for (const std::int64_t cash : {0, 300, 1000})
            for (const std::uint32_t ratio : {250'000U, 500'000U, 1'000'000U}) {
                Account a{};
                a.position = {pos};
                a.cash = {cash * money_scale};
                for (const auto& r : {OrderRecord{order(1, Side::buy, 2),
                                                  {},
                                                  OrderState::submitted,
                                                  {},
                                                  {},
                                                  OrderState::submitted,
                                                  {80 * money_scale},
                                                  {1000}},
                                      OrderRecord{order(2, Side::buy, 2),
                                                  {},
                                                  OrderState::submitted,
                                                  {},
                                                  {},
                                                  OrderState::submitted,
                                                  {140 * money_scale},
                                                  {3000}},
                                      OrderRecord{order(3, Side::sell, 2),
                                                  {},
                                                  OrderState::submitted,
                                                  {},
                                                  {},
                                                  OrderState::submitted,
                                                  {70 * money_scale},
                                                  {2000}},
                                      OrderRecord{order(4, Side::sell, 2),
                                                  {},
                                                  OrderState::submitted,
                                                  {},
                                                  {},
                                                  OrderState::submitted,
                                                  {130 * money_scale},
                                                  {0}}}) {
                    const auto proposal = reserve_proposal(a, r.request.side, r.request.quantity,
                                                           r.reserve_price, r.reserve_fee);
                    CHECK(proposal);
                    a = proposal.value;
                }
                const CapitalConfig config{true, {3}, {200 * money_scale}, ratio, ratio / 2, 0, 0};
                const auto bound =
                    evaluate_capital(a, {100 * money_scale}, {110 * money_scale}, config);
                CHECK(bound.status == Status::ok);
                for (std::int64_t b1 = 0; b1 <= 2; ++b1)
                    for (std::int64_t b2 = 0; b2 <= 2; ++b2)
                        for (std::int64_t s1 = 0; s1 <= 2; ++s1)
                            for (std::int64_t s2 = 0; s2 <= 2; ++s2) {
                                const auto q = pos + b1 + b2 - s1 - s2;
                                const auto x = cash * money_scale - 80 * money_scale * b1 -
                                               140 * money_scale * b2 + 70 * money_scale * s1 +
                                               130 * money_scale * s2 - 1000 * b1 - 3000 * b2 -
                                               2000 * s1;
                                const auto equity = x + q * (q >= 0 ? 100 : 110) * money_scale;
                                const auto gross = std::abs(q) * 110 * money_scale;
                                const auto required = (gross * ratio + 999'999) / 1'000'000;
                                CHECK(bound.cash_gap.value >=
                                      std::max<std::int64_t>(0, -x - 200 * money_scale));
                                CHECK(bound.short_gap.value >= std::max<std::int64_t>(0, -q - 3));
                                CHECK(bound.initial_gap.value >=
                                      std::max<std::int64_t>(0, required - equity));
                                CHECK(bound.minimum_equity.value <= equity);
                            }
            }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::invalid_argument("Expected corrections cash accrual capital");
        const std::string group = argv[1];
        if (group == "corrections")
            corrections();
        else if (group == "cash")
            cash();
        else if (group == "accrual")
            accrual();
        else if (group == "combinations")
            combinations();
        else if (group == "capital")
            capital();
        else
            throw std::invalid_argument("Unknown group");
        std::cout << group << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
