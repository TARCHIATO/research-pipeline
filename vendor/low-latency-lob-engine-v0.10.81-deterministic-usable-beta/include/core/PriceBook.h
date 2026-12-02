#ifndef PRICE_BOOK_H
#define PRICE_BOOK_H

#include <vector>
#include <string>
#include <string_view>
#include <algorithm>
#include <iostream>
#include <cstring>
#include "OrderStructures.h"
#include "core/MethodTrace.h"

// Represents a single price level together with its FIFO order queue
struct PriceLevel {
    uint32_t price;
    OrderQueue queue;
};

class alignas(64) PriceBook {
public:
    // Price books are default-constructed for every ticker slot
    // Do not reserve hundreds of megabytes for instruments that never become active, production startup can explicitly prewarm active books instead
    PriceBook() = default;

    void reserve_price_levels(std::size_t levels_per_side) {
        bids.reserve(levels_per_side);
        asks.reserve(levels_per_side);
    }

    std::size_t memory_bytes() const noexcept {
        return (bids.capacity() + asks.capacity()) * sizeof(PriceLevel);
    }

    std::size_t price_level_count() const noexcept {
        return bids.size() + asks.size();
    }

    // Deep offline inspection of price ordering and intrusive FIFO structure.
    // The callback is invoked once for every structurally reachable order.
    template <typename Function>
    bool for_each_order_checked(std::size_t maximum_orders,
                                Function&& function) const {
        for (std::size_t index = 0; index < bids.size(); ++index) {
            if (index > 0 && bids[index - 1].price <= bids[index].price) return false;
            const PriceLevel& level = bids[index];
            if (level.queue.empty()) return false;
            bool fields_valid = true;
            if (!level.queue.for_each_checked(maximum_orders, [&](const Order& order) {
                    if (order.side != 'B' || order.price != level.price) {
                        fields_valid = false;
                    }
                    function(order);
                }) || !fields_valid) {
                return false;
            }
        }

        for (std::size_t index = 0; index < asks.size(); ++index) {
            if (index > 0 && asks[index - 1].price >= asks[index].price) return false;
            const PriceLevel& level = asks[index];
            if (level.queue.empty()) return false;
            bool fields_valid = true;
            if (!level.queue.for_each_checked(maximum_orders, [&](const Order& order) {
                    if (order.side != 'S' || order.price != level.price) {
                        fields_valid = false;
                    }
                    function(order);
                }) || !fields_valid) {
                return false;
            }
        }
        return true;
    }

    // Assigns the ticker symbol dynamically after default initialization without allocations
    void set_symbol(std::string_view ticker) {
        // Zero out the array first, then copy the characters
        std::memset(symbol, ' ', 8);
        std::memcpy(symbol, ticker.data(), std::min<size_t>(8, ticker.size()));
    }

    // Insert an order into its corresponding side and price level
    void add_order(Order* o) {
        METHOD_TRACE("PriceBook::add_order");
        if (o->side == 'B') {
            // Most continuous-feed updates hit the current BBO.
			// Avoid a binary search in that dominant case, non-best levels retain the sorted-ladder path below
            if (!bids.empty() && bids.front().price == o->price) [[likely]] {
                bids.front().queue.push_back(o);
                return;
            }
            // Binary search over a contiguous memory layout
            auto it = std::lower_bound(
                bids.begin(),
                bids.end(),
                o->price,
                [](const PriceLevel& level, uint32_t price) {
                    return level.price > price;
                });

            if (it != bids.end() && it->price == o->price) {
                // Reuse the existing price level
                it->queue.push_back(o);
            }
            else {
                // Create a new price level while preserving price ordering
                PriceLevel level{ o->price, OrderQueue() };
                level.queue.push_back(o);
                bids.insert(it, level);
            }
        }
        else if (o->side == 'S') {
            if (!asks.empty() && asks.front().price == o->price) [[likely]] {
                asks.front().queue.push_back(o);
                return;
            }
            // Binary search over the ask side
            auto it = std::lower_bound(
                asks.begin(),
                asks.end(),
                o->price,
                [](const PriceLevel& level, uint32_t price) {
                    return level.price < price;
                });

            if (it != asks.end() && it->price == o->price) {
                it->queue.push_back(o);
            }
            else {
                PriceLevel level{ o->price, OrderQueue() };
                level.queue.push_back(o);
                asks.insert(it, level);
            }
        }
    }

    // Remove an order from its price level
    // The caller is expected to have already resolved the Order pointer through the global OrderMap
    void remove_order(Order* o) {
        METHOD_TRACE("PriceBook::remove_order");
        if (o->side == 'B') {
            if (!bids.empty() && bids.front().price == o->price) [[likely]] {
                bids.front().queue.remove(o);
                if (bids.front().queue.empty()) bids.erase(bids.begin());
                return;
            }
            auto it = std::lower_bound(
                bids.begin(),
                bids.end(),
                o->price,
                [](const PriceLevel& level, uint32_t price) {
                    return level.price > price;
                });

            if (it != bids.end() && it->price == o->price) {
                // Intrusive linked lists provide constant-time removal
                it->queue.remove(o);

                // Remove empty price levels to keep the price ladder compact
                if (it->queue.empty()) {
                    bids.erase(it);
                }
            }
        }
        else if (o->side == 'S') {
            if (!asks.empty() && asks.front().price == o->price) [[likely]] {
                asks.front().queue.remove(o);
                if (asks.front().queue.empty()) asks.erase(asks.begin());
                return;
            }
            auto it = std::lower_bound(
                asks.begin(),
                asks.end(),
                o->price,
                [](const PriceLevel& level, uint32_t price) {
                    return level.price < price;
                });

            if (it != asks.end() && it->price == o->price) {
                it->queue.remove(o);

                if (it->queue.empty()) {
                    asks.erase(it);
                }
            }
        }
    }

    // Return the current best bid price
    uint32_t get_best_bid() const {
        if (bids.empty()) return 0;

        // The best bid is always stored at the front of the descending price ladder
        return bids.front().price;
    }

    // Return the current best ask price
    uint32_t get_best_ask() const {
        if (asks.empty()) return 0;

        // The best ask is always stored at the front of the ascending price ladder
        return asks.front().price;
    }

    // Display the current best bid and offer
    // Intended exclusively for debugging and functional validation
    void print_top_of_book() const {
        uint32_t bb = get_best_bid();
        uint32_t ba = get_best_ask();

        // Convert the 8-byte char array back to a string_view for printing
        std::string_view sym_view(symbol, 8);

        std::cout << "[" << sym_view << "] BBO -> "
            << "Bid: " << (bb > 0 ? std::to_string(bb / 10000.0) : "N/A") << " | "
            << "Ask: " << (ba > 0 ? std::to_string(ba / 10000.0) : "N/A") << "\n";
    }

private:
    // Instrument identifier using zero-allocation 8-byte fixed array
    char symbol[8] = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};

    // Contiguous price ladders
    //
    // This replaces node-based containers (std::map) with cache-friendly storage
    // The trade-off is O(N) insertion cost when a new price level is created 
    // Compensated by better memory locality during market data processing
    std::vector<PriceLevel> bids;
    std::vector<PriceLevel> asks;
};

#endif
