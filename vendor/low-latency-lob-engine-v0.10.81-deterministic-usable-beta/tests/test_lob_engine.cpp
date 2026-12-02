#include <iostream>
#include <cassert>
#include <string>
#include "core/LobEngine.h"

// Console formatting helpers used to clearly separate validation results
#define TEST_PASS(msg) std::cout << "\033[32m[PASS]\033[0m " << msg << "\n"
#define TEST_FAIL(msg) std::cout << "\033[31m[FAIL]\033[0m " << msg << "\n"
#define TEST_SECTION(msg) std::cout << "\n=== " << msg << " ===\n"

void test_price_priority() {
    TEST_SECTION("Test 1: Order insertion & price priority validation (AAPL)");

    LobEngine engine;
    const char* ticker = "AAPL    ";

    // Insert three buy orders at different price levels
    // The order book must prioritize the highest bid price
    //
    // Expected ordering:
    // 151.00 > 150.00 > 149.00
    engine.on_add_order(1, 'B', 100, ticker, 1500000);
    engine.on_add_order(2, 'B', 100, ticker, 1510000);
    engine.on_add_order(3, 'B', 100, ticker, 1490000);

    // Best bid must always correspond to the highest available buy price
    assert(engine.get_best_bid("AAPL") == 1510000);
    TEST_PASS("Best Bid correctly identified (descending price priority validated)");

    // Insert three sell orders at different price levels
    // The order book must prioritize the lowest ask price
    engine.on_add_order(4, 'S', 100, ticker, 1530000);
    engine.on_add_order(5, 'S', 100, ticker, 1520000);
    engine.on_add_order(6, 'S', 100, ticker, 1540000);

    // Best ask must always correspond to the lowest available sell price
    assert(engine.get_best_ask("AAPL") == 1520000);
    TEST_PASS("Best Ask correctly identified (ascending price priority validated)");
}


void test_executions() {
    TEST_SECTION("Test 2: Partial and full order execution handling (MSFT)");

    LobEngine engine;
    const char* ticker = "MSFT    ";

    // Insert a buy order requesting 500 shares at 300.00
    engine.on_add_order(10, 'B', 500, ticker, 3000000);
    assert(engine.get_order_shares(10) == 500);


    // Partial execution:
    // 200 shares are matched while the remaining quantity stays active
    engine.on_order_executed(10, 200);

    // Remaining quantity should be 300 shares
    // The price level must remain active inside the order book
    assert(engine.get_order_shares(10) == 300);
    assert(engine.get_best_bid("MSFT") == 3000000);

    TEST_PASS("Partial execution: Quantity reduced while price level remains active");


    // Full execution:
    // The remaining 300 shares are completely filled
    engine.on_order_executed(10, 300);

    // The order must be removed from the system
    // The corresponding price level must also disappear
    assert(engine.get_order_shares(10) == 0);
    assert(engine.get_best_bid("MSFT") == 0);

    TEST_PASS("Full execution: Order removed and price level cleaned");
}


void test_cancellations() {
    TEST_SECTION("Test 3: Order cancellations (X) and deletions (D) (TSLA)");

    LobEngine engine;
    const char* ticker = "TSLA    ";

    // Insert a sell order with 1000 shares
    engine.on_add_order(20, 'S', 1000, ticker, 2000000);


    // Partial cancellation:
    // Reduce available liquidity by cancelling 400 shares
    engine.on_order_cancel(20, 400);

    assert(engine.get_order_shares(20) == 600);
    TEST_PASS("Partial cancellation (Cancel 'X') validated");


    // Full deletion:
    // Remove the order completely from the order book
    engine.on_order_delete(20);

    assert(engine.get_order_shares(20) == 0);
    assert(engine.get_best_ask("TSLA") == 0);

    TEST_PASS("Full deletion (Delete 'D') validated");
}


void test_replacements() {
    TEST_SECTION("Test 4: Order replacement handling (U) (NVDA)");

    LobEngine engine;
    const char* ticker = "NVDA    ";

    // Insert an initial order at 400.00
    engine.on_add_order(30, 'B', 100, ticker, 4000000);

    assert(engine.get_best_bid("NVDA") == 4000000);


    // Replace event:
    // ITCH represents replacement as a new order ID replacing the original one
    //
    // The original order (ID 30) should disappear
    // The replacement order (ID 31) should contain the updated quantity and price
    engine.on_order_replace(30, 31, 200, 4050000);


    // Validate that the original order has been removed
    assert(engine.get_order_shares(30) == 0);

    // Validate that the replacement order has been inserted correctly
    assert(engine.get_order_shares(31) == 200);

    // Validate that the best bid reflects the new price level
    assert(engine.get_best_bid("NVDA") == 4050000);

    TEST_PASS("Replacement (Replace 'U'): Original ID removed, new order inserted, price updated");
}


int main() {
    std::cout << "=======================================\n";
    std::cout << "  STARTING LOB ENGINE TEST SUITE\n";
    std::cout << "=======================================\n";

    test_price_priority();
    test_executions();
    test_cancellations();
    test_replacements();

    std::cout << "\n=======================================\n";
    std::cout << "\033[32mALL TESTS PASSED SUCCESSFULLY!\033[0m\n";
    std::cout << "=======================================\n";

    return 0;
}
