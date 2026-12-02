#ifndef CORE_PUBLICATION_RING_H
#define CORE_PUBLICATION_RING_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include "core/BookEvent.h"
#include "core/SpscRingBuffer.h"

// Lock-free SPSC event channel between the matching engine and publisher.
// Capacity is fixed to avoid runtime allocation and preserve predictable latency.
namespace core {

using PublicationRing = SpscRingBuffer<BookEvent, 65536>;

// One explicitly owned channel connects exactly one engine producer to one
// publisher consumer. Counters belong to the same stream, preventing failures
// in one engine instance from contaminating another instance's health state.
class PublicationChannel final {
public:
    PublicationChannel() = default;
    PublicationChannel(const PublicationChannel&) = delete;
    PublicationChannel& operator=(const PublicationChannel&) = delete;

    [[nodiscard]] bool try_publish(const BookEvent& event) noexcept {
        if (ring_.try_push(event)) [[likely]] return true;
        drops_.fetch_add(1, std::memory_order_relaxed);
        compromised_.store(true, std::memory_order_release);
        return false;
    }

    [[nodiscard]] bool try_consume(BookEvent& event) noexcept {
        return ring_.try_pop(event);
    }

    [[nodiscard]] std::size_t size_approx() const noexcept {
        return ring_.size_approx();
    }

    void mark_compromised() noexcept {
        compromised_.store(true, std::memory_order_release);
    }

    [[nodiscard]] uint64_t dropped_events() const noexcept {
        return drops_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] bool compromised() const noexcept {
        return compromised_.load(std::memory_order_acquire);
    }

private:
    PublicationRing ring_;
    std::atomic<uint64_t> drops_{0};
    std::atomic<bool> compromised_{false};
};

} // namespace core

#endif
