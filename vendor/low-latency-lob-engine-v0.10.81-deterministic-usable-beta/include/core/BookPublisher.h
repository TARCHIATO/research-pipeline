#ifndef CORE_BOOK_PUBLISHER_H
#define CORE_BOOK_PUBLISHER_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "core/BookEvent.h"
#include "core/Metrics.h"
#include "core/MmapAppendWriter.h"
#include "core/PublicationRing.h"
#include "core/SpscRingBuffer.h"
#include "core/UdpMulticastPublisher.h"

// Two-stage event distribution pipeline separating optional legacy persistence
// from live delivery.
//
// LobEngine -> ArchiverThread -> mmap journal
//                       |
//                       v
//                MulticastThread -> UDP feed
//
// When enabled, the legacy archive path is lossless under normal operation.
// Portable normalized-event persistence disables that sink and uses this class
// only for ordered BookEvent fan-out. Network delivery remains isolated.
namespace core {

class BookPublisher {
  public:
    struct Config {
        std::string multicast_group = "239.255.0.1";
        uint16_t multicast_port = 30300;
        uint8_t multicast_ttl = 1;
        bool multicast_loopback = false; // Enable for local feed validation

        bool archive_enabled = true;
        std::string mmap_filepath = "lob_events.bin";
        std::size_t mmap_initial_capacity_bytes = std::size_t{1} << 30; // 1 GiB
        std::size_t journal_rotate_bytes = 0;
        std::size_t journal_retention_segments = 4;
        std::size_t archive_batch_size = 256;

        int archiver_core_id = 3;  // Dedicated persistence core
        int multicast_core_id = 4; // Dedicated network publishing core

        // Zero enables busy-spin polling for minimum latency.
        uint32_t idle_sleep_ns = 0;
        uint64_t initial_sequence = 0;
        Metrics *metrics = nullptr;
    };

    struct Stats {
        uint64_t events_archived = 0;     // Persisted event count
        uint64_t events_forwarded = 0;    // Events offered to live delivery
        uint64_t mmap_events_written = 0; // Events committed by mmap writer
        uint64_t engine_ring_drops = 0;   // Engine-to-archiver overflow count
        bool publication_stream_compromised = false;
        uint64_t multicast_ring_drops = 0; // Live-feed queue overflow count
        uint64_t datagrams_sent = 0;
        uint64_t udp_send_failures = 0;
        uint64_t journal_write_failures = 0;
    };

    BookPublisher(PublicationChannel &channel, Config config);
    ~BookPublisher();

    BookPublisher(const BookPublisher &) = delete;
    BookPublisher &operator=(const BookPublisher &) = delete;

    // Start background publication workers.
    void start();

    // Stop workers and release execution threads.
    void stop();

    // Drain pending events before shutdown with a bounded wait period.
    void drain_and_stop(
        std::chrono::milliseconds timeout = std::chrono::milliseconds(2000));
    bool wait_until_idle(std::chrono::milliseconds timeout =
                             std::chrono::milliseconds(2000)) const;

    bool running() const { return running_.load(std::memory_order_relaxed); }

    Stats stats() const;

  private:
    void run_archiver_loop();
    void run_multicast_loop();
    bool rotate_journal();

    Config config_;
    PublicationChannel &channel_;
    std::unique_ptr<MmapAppendWriter> mmap_sink_;
    std::unique_ptr<UdpMulticastPublisher> udp_sink_;

    // Decouples durable storage latency from network publication latency.
    SpscRingBuffer<BookEvent, 16384> multicast_ring_;

    std::thread archiver_thread_;
    std::thread multicast_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> archiver_inflight_{false};
    std::atomic<bool> multicast_inflight_{false};

    uint64_t next_seq_no_ = 0; // Owned exclusively by the archiver thread

    // Independent monitoring counters; relaxed ordering is sufficient.
    std::atomic<uint64_t> events_archived_{0};
    std::atomic<uint64_t> events_forwarded_{0};
    std::atomic<uint64_t> multicast_ring_drops_{0};
    std::atomic<uint64_t> datagrams_sent_{0};
    std::atomic<uint64_t> udp_send_failures_{0};
    std::atomic<uint64_t> journal_write_failures_{0};
};

} // namespace core

#endif
