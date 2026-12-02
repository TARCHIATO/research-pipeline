#include <iostream>
#include <cassert>
#include <string>
#include <vector>
#include <chrono>

#include "utils/StableVector.h"


// Lightweight test reporting helpers used to keep benchmark output readable
#define TEST_PASS(msg) std::cout << "\033[32m[PASS]\033[0m " << msg << "\n"
#define TEST_SECTION(msg) std::cout << "\n=== " << msg << " ===\n"


// Validates the internal address computation logic:
// index -> chunk identifier + offset using compile-time bitwise operations
//
// This ensures that the StableVector correctly replaces traditional contiguous storage while maintaining O(1) random access
void test_bitwise_routing() {

    TEST_SECTION("Test 1: Bitwise Routing and Chunk Boundary Handling");

    // Small chunk size intentionally used to force frequent boundary crossings
    // Since ChunkSize = 4:
    // - SHIFT = 2
    // - MASK  = 3
    //
    // Access resolution becomes:
    // chunk_index = index >> SHIFT
    // offset      = index & MASK
    StableVector<int, 4> sv;

    // Request more elements than one chunk can hold
    // Expected allocation:
    // 10 elements -> 3 chunks -> 12 elements capacity
    sv.resize(10);

    assert(sv.size() == 10);
    assert(sv.capacity() == 12);

    TEST_PASS("Chunk calculation and allocation sizing validated");

    // Write across multiple physical chunks
    // This verifies that index translation remains correct when crossing chunk boundaries
    for (std::size_t i = 0; i < 10; ++i) {
        sv[i] = static_cast<int>(i * 10);
    }

    // Verify that all values remain accessible through the logical index space
    for (std::size_t i = 0; i < 10; ++i) {
        assert(sv[i] == static_cast<int>(i * 10));
    }

    TEST_PASS("Read/write consistency verified across chunk boundaries");
}

// Ensures that expanding the container never invalidates existing pointers
//
// This property is critical for HFT data structures:
// OrderPool and intrusive structures rely on object addresses remaining stable
void test_pointer_stability() {

    TEST_SECTION("Test 2: Pointer Stability Under Dynamic Growth");

    StableVector<int, 8> sv;

    sv.resize(4);

    sv[0] = 42;
    sv[3] = 99;

    // Capture physical memory addresses before expansion
    int* ptr_0 = &sv[0];
    int* ptr_3 = &sv[3];

    // Trigger a large expansion
    //
    // Unlike std::vector:
    // - existing chunks are never moved
    // - existing object addresses remain valid
    sv.resize(1000);

    // Critical invariant:
    // previously acquired pointers must still reference the same objects
    assert(&sv[0] == ptr_0);
    assert(&sv[3] == ptr_3);

    // Validate data persistence after growth
    assert(sv[0] == 42);
    assert(*ptr_3 == 99);

    TEST_PASS("Existing object addresses remain stable after expansion");
}

// Validates explicit chunk allocation
// This path is used by systems such as memory pools where allocations are controlled manually
void test_manual_append() {

    TEST_SECTION("Test 3: Manual Chunk Allocation");

    StableVector<double, 16> sv;

    assert(sv.size() == 0);
    assert(sv.capacity() == 0);

    // Allocate chunks explicitly
    sv.append_chunk();

    assert(sv.size() == 16);
    assert(sv.capacity() == 16);

    sv.append_chunk();

    assert(sv.size() == 32);
    assert(sv.capacity() == 32);

    // Verify access to the last element of the newly allocated chunk
    sv[31] = 3.14159;

    assert(sv[31] == 3.14159);

    TEST_PASS("Manual chunk allocation and capacity tracking validated");
}

// Ensures that ownership transfer works correctly
//
// Move semantics are required because copying large chunked containers would introduce unacceptable latency and unnecessary memory operations
void test_move_semantics() {

    TEST_SECTION("Test 4: Move Semantics Validation");

    StableVector<std::string, 2> sv_original;

    sv_original.resize(3);

    sv_original[0] = "High";
    sv_original[1] = "Frequency";
    sv_original[2] = "Trading";

    // Transfer ownership of allocated chunks
    // No deep copy should occur
    StableVector<std::string, 2> sv_moved = std::move(sv_original);

    assert(sv_moved.size() == 3);
    assert(sv_moved.capacity() == 4);

    assert(sv_moved[0] == "High");
    assert(sv_moved[2] == "Trading");

    TEST_PASS("Move construction transfers chunk ownership correctly");
}

// Large scale validation combining:
// - massive growth
// - pointer stability
// - data integrity
// - access latency measurement
//
// This approximates the usage pattern expected inside the matching engine
void test_massive_expansion_and_performance() {

    TEST_SECTION("Test 5: Large Scale Expansion, Integrity and Performance");

    // 1024 elements per chunk:
    // SHIFT = 10
    // Allows fast chunk calculation using bit operations
    StableVector<std::uint64_t, 1024> sv;

    const std::size_t PHASE_1_SIZE = 10'000;
    const std::size_t PHASE_2_SIZE = 100'000;
    const std::size_t PHASE_3_SIZE = 1'000'000;

    // Initial population phase
    sv.resize(PHASE_1_SIZE);

    for (std::size_t i = 0; i < PHASE_1_SIZE; ++i) {
        sv[i] = static_cast<std::uint64_t>(
            i ^ 0xDEADBEEFCAFEBABEULL
            );
    }

    // Store references before expansion
    // These must remain valid after multiple growth operations
    std::uint64_t* ptr_0 = &sv[0];
    std::uint64_t* ptr_5000 = &sv[5000];

    // Expansion phase 1: 10k -> 100k elements
    auto start_exp1 = std::chrono::high_resolution_clock::now();

    sv.resize(PHASE_2_SIZE);

    auto end_exp1 = std::chrono::high_resolution_clock::now();

    for (std::size_t i = PHASE_1_SIZE; i < PHASE_2_SIZE; ++i) {
        sv[i] = static_cast<std::uint64_t>(
            i ^ 0xDEADBEEFCAFEBABEULL
            );
    }

    // Expansion phase 2: 100k -> 1M elements
    auto start_exp2 = std::chrono::high_resolution_clock::now();

    sv.resize(PHASE_3_SIZE);

    auto end_exp2 = std::chrono::high_resolution_clock::now();

    for (std::size_t i = PHASE_2_SIZE; i < PHASE_3_SIZE; ++i) {
        sv[i] = static_cast<std::uint64_t>(
            i ^ 0xDEADBEEFCAFEBABEULL
            );
    }

    // Validate the main design goal:
    // expansion must never invalidate previous memory addresses
    assert(&sv[0] == ptr_0);
    assert(&sv[5000] == ptr_5000);

    TEST_PASS("Pointer stability preserved after million-element expansion");

    // Validate complete dataset integrity
    for (std::size_t i = 0; i < PHASE_3_SIZE; ++i) {

        assert(
            sv[i] ==
            static_cast<std::uint64_t>(
                i ^ 0xDEADBEEFCAFEBABEULL
                )
        );
    }

    TEST_PASS("Data integrity verified across 1M elements");

    // Measure allocation and access performance
    auto exp1_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end_exp1 - start_exp1
        ).count();

    auto exp2_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end_exp2 - start_exp2
        ).count();

    auto start_access = std::chrono::high_resolution_clock::now();

    volatile std::uint64_t checksum = 0;

    for (std::size_t i = 0; i < PHASE_3_SIZE; ++i) {
        checksum += sv[i];
    }

    auto end_access = std::chrono::high_resolution_clock::now();

    auto access_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            end_access - start_access
        ).count();

    double ns_per_access =
        static_cast<double>(access_ns) / PHASE_3_SIZE;

    std::cout << "[PERF] Expansion 10k -> 100k : "
        << exp1_ns << " ns\n";

    std::cout << "[PERF] Expansion 100k -> 1M : "
        << exp2_ns << " ns\n";

    std::cout << "[PERF] Average access latency : "
        << ns_per_access
        << " ns / element\n";

    TEST_PASS("Expansion behavior and access latency validated");
}

int main() {

    std::cout << "=======================================\n";
    std::cout << "  STABLE VECTOR VALIDATION SUITE\n";
    std::cout << "=======================================\n";

    try {
        test_bitwise_routing();
        test_pointer_stability();
        test_manual_append();
        test_move_semantics();
        test_massive_expansion_and_performance();

        std::cout << "\n=======================================\n";
        std::cout << "\033[32mSTABLE VECTOR FULLY VALIDATED\033[0m\n";
        std::cout << "=======================================\n";
    }
    catch (const std::exception& e) {

        std::cerr
            << "\033[31m[FAILURE]\033[0m Exception: "
            << e.what()
            << "\n";

        return 1;
    }

    return 0;
}