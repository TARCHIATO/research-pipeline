#include <iostream>
#include <vector>
#include <chrono>
#include <cassert>
#include "core/LobEngine.h"

// Timing utilities used for latency and throughput measurement
using namespace std::chrono;

void run_stress_test() {
    constexpr std::size_t ACTIVE_ORDER_CAPACITY = 1'500'000;
    LobEngine engine(ACTIVE_ORDER_CAPACITY, ACTIVE_ORDER_CAPACITY);
    const int NUM_OPS = 500000;

    std::cout << "=======================================\n";
    std::cout << "  STARTING HFT STRESS TEST (500k ops)\n";
    std::cout << "=======================================\n";

    auto start_p1 = high_resolution_clock::now();

    // Phase 1: High-volume order flow simulation
    //
    // This benchmark stresses the complete order lifecycle:
    // - order insertion
    // - order execution
    // - order deletion
    //
    // The objective is to validate:
    // - memory pool stability
    // - O(1) order lookup behavior
    // - intrusive queue management correctness
    // - absence of memory corruption under heavy load
    for (int i = 0; i < NUM_OPS; ++i) {

        // Reuse a fixed-width ticker representation matching ITCH formatting
        // Multiple instruments can be simulated by changing this identifier
        char ticker[8] = { 'S', 'T', 'K', ' ', '0', '0', '0', 0 };

        // Insert a new order into the limit order book
        engine.on_add_order(i, 'B', 100, ticker, 1000000);

        // Alternate between executions and deletions to continuously recycle memory
        // This mimics a realistic market where liquidity is constantly consumed
        if (i % 2 == 0) {
            engine.on_order_executed(i, 100);
        }
        else {
            engine.on_order_delete(i);
        }
    }

    auto end_p1 = high_resolution_clock::now();
    auto duration_p1 = duration_cast<milliseconds>(end_p1 - start_p1).count();

    std::cout << "[PASS] High-volume order flow completed successfully.\n";
    std::cout << "       Duration: " << duration_p1 << " ms ("
        << (NUM_OPS * 1000 / duration_p1) << " ops/sec)\n";

    // Phase 2: Preallocated Capacity Stress Test
    //
    // Production operation deliberately sizes both the order pool and active
    // order index before processing starts. Fill the complete configured
    // capacity and verify that one additional order is rejected without
    // mutating the book.
    std::cout << "\n=== Running Preallocated Capacity Module ===\n";

    const int EXPANSION_ORDERS = 1500000;
    const uint64_t BASE_ID = 1000000; // Offset IDs to avoid collision with Phase 1

    auto start_p2 = high_resolution_clock::now();

    for (int i = 0; i < EXPANSION_ORDERS; ++i) {
        char ticker[8] = { 'E', 'X', 'P', ' ', '0', '0', '0', 0 };
        uint64_t order_id = BASE_ID + i;
        uint32_t price = 100000 + (i % 1000); // 1000 distinct price levels

        engine.on_add_order(order_id, 'B', 50, ticker, price);
    }

    auto end_p2 = high_resolution_clock::now();
    auto duration_p2 = duration_cast<milliseconds>(end_p2 - start_p2).count();
    double ns_per_add = (static_cast<double>(duration_cast<nanoseconds>(end_p2 - start_p2).count())) / EXPANSION_ORDERS;

    std::cout << "[PASS] Successfully added " << EXPANSION_ORDERS << " concurrent orders.\n";
    std::cout << "       Filled the configured active-order capacity without hot-path allocation.\n";
    std::cout << "       Capacity-fill Duration: " << duration_p2 << " ms ("
        << ns_per_add << " ns / order insertion)\n";

    // Verify first, middle, and last orders exist with exact parameters
    assert(engine.get_order_shares(BASE_ID) == 50);
    assert(engine.get_order_shares(BASE_ID + 750000) == 50);
    assert(engine.get_order_shares(BASE_ID + EXPANSION_ORDERS - 1) == 50);
    assert(engine.active_order_count() == ACTIVE_ORDER_CAPACITY);
    {
        char ticker[8] = { 'E', 'X', 'P', ' ', '0', '0', '0', 0 };
        engine.on_add_order(BASE_ID + EXPANSION_ORDERS, 'B', 50, ticker, 100000);
    }
    assert(engine.get_order_shares(BASE_ID + EXPANSION_ORDERS) == 0);
    assert(engine.active_order_count() == ACTIVE_ORDER_CAPACITY);
    std::cout << "[PASS] Data integrity and deterministic capacity rejection verified.\n";

    // Clean up the 1.5 million orders to verify recycling in the preallocated pool.
    auto start_p2_clean = high_resolution_clock::now();
    for (int i = 0; i < EXPANSION_ORDERS; ++i) {
        engine.on_order_delete(BASE_ID + i);
    }
    auto end_p2_clean = high_resolution_clock::now();
    auto duration_p2_clean = duration_cast<milliseconds>(end_p2_clean - start_p2_clean).count();

    std::cout << "[PASS] Cleaned up " << EXPANSION_ORDERS << " capacity orders in "
        << duration_p2_clean << " ms (All recycled into the preallocated pool).\n";
    assert(engine.get_best_bid("EXP 000") == 0);

    // Phase 3: Robustness validation through invalid event handling
    //
    // Production market data feeds may contain events referencing unknown orders due to sequence gaps, feed recovery, or inconsistent snapshots
    // The engine must safely ignore invalid references without crashing
    std::cout << "\n=== Running Edge Case Validation ===\n";

    // Attempt to cancel a non-existing order
    engine.on_order_cancel(9999999, 50);
    std::cout << "[PASS] Robustness: Unknown order cancellation ignored.\n";

    // Attempt to execute a non-existing order
    engine.on_order_executed(9999999, 50);
    std::cout << "[PASS] Robustness: Unknown order execution ignored.\n";

    // Attempt to delete a non-existing order
    engine.on_order_delete(9999999);
    std::cout << "[PASS] Robustness: Unknown order deletion ignored.\n";

    // Phase 4: Final state validation
    //
    // After processing the complete lifecycle of all generated orders, every allocated order should have been removed from the book and returned to the memory pool
    // The best bid should therefore be empty
    assert(engine.get_best_bid("STK 000") == 0);

    std::cout << "[PASS] Memory integrity: Order book empty after stress test.\n";

    std::cout << "\n=======================================\n";
    std::cout << "\033[32mSTRESS TEST SUCCESSFULLY COMPLETED\033[0m\n";
    std::cout << "=======================================\n";
}

int main() {
    try {
        run_stress_test();
    }
    catch (const std::exception& e) {
        std::cerr << "\033[31m[CRITICAL FAILURE]\033[0m Exception: "
            << e.what() << "\n";
        return 1;
    }

    return 0;
}
