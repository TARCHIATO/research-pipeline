#include "core/BookPublisher.h"
#include "core/PublicationRing.h"
#include "utils/ThreadUtils.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <thread>
#include <vector>

namespace core {

BookPublisher::BookPublisher(PublicationChannel &channel, Config config)
    : config_(std::move(config)), channel_(channel),
      next_seq_no_(config_.initial_sequence) {
    if (config_.archive_enabled) {
        mmap_sink_ = std::make_unique<MmapAppendWriter>(
            config_.mmap_filepath, config_.mmap_initial_capacity_bytes);
    }
    udp_sink_ = std::make_unique<UdpMulticastPublisher>(
        config_.multicast_group, config_.multicast_port, config_.multicast_ttl,
        config_.multicast_loopback);
}

BookPublisher::~BookPublisher() { stop(); }

void BookPublisher::start() {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return; // Publisher already active
    }
    archiver_thread_ = std::thread(&BookPublisher::run_archiver_loop, this);
    multicast_thread_ = std::thread(&BookPublisher::run_multicast_loop, this);
}

void BookPublisher::stop() {
    running_.store(false, std::memory_order_release);
    if (archiver_thread_.joinable())
        archiver_thread_.join();
    if (multicast_thread_.joinable())
        multicast_thread_.join();
}

// Assign global sequence numbers, persist events, then forward them to the
// multicast pipeline.
void BookPublisher::run_archiver_loop() {
    ThreadUtils::pin_current_thread(config_.archiver_core_id);

    std::array<BookEvent, 256> batch{};
    while (running_.load(std::memory_order_relaxed) ||
           channel_.size_approx() != 0) {
        archiver_inflight_.store(true, std::memory_order_release);
        if (!channel_.try_consume(batch[0])) {
            archiver_inflight_.store(false, std::memory_order_release);
            if (config_.idle_sleep_ns > 0) {
                std::this_thread::sleep_for(
                    std::chrono::nanoseconds(config_.idle_sleep_ns));
            }
            continue; // Spin by default to minimize publication latency
        }

        // Single-threaded sequence assignment guarantees a globally ordered event
        // stream.
        const std::size_t limit = std::min<std::size_t>(
            batch.size(), std::max<std::size_t>(1, config_.archive_batch_size));
        std::size_t count = 1;
        while (count < limit && channel_.try_consume(batch[count]))
            ++count;
        for (std::size_t index = 0; index < count; ++index)
            batch[index].seq_no = next_seq_no_++;

        if (config_.archive_enabled) {
            if (!mmap_sink_->is_open() ||
                !mmap_sink_->append_batch(batch.data(), count)) {
                journal_write_failures_.fetch_add(1, std::memory_order_relaxed);
                channel_.mark_compromised();
                running_.store(false, std::memory_order_release);
                archiver_inflight_.store(false, std::memory_order_release);
                break;
            }
            events_archived_.fetch_add(count, std::memory_order_relaxed);

            if (config_.journal_rotate_bytes != 0 &&
                mmap_sink_->bytes_written() >= config_.journal_rotate_bytes &&
                !rotate_journal()) {
                journal_write_failures_.fetch_add(1, std::memory_order_relaxed);
                channel_.mark_compromised();
                running_.store(false, std::memory_order_release);
                archiver_inflight_.store(false, std::memory_order_release);
                break;
            }
        }

        // Never block persistence on downstream multicast congestion.
        for (std::size_t index = 0; index < count; ++index) {
            if (!multicast_ring_.try_push(batch[index])) [[unlikely]] {
                multicast_ring_drops_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        events_forwarded_.fetch_add(count, std::memory_order_relaxed);
        archiver_inflight_.store(false, std::memory_order_release);
    }
}

bool BookPublisher::rotate_journal() {
    if (!config_.archive_enabled || mmap_sink_ == nullptr)
        return false;
    mmap_sink_.reset();
    std::error_code error;
    std::size_t index = 0;
    for (const auto &entry : std::filesystem::directory_iterator(
             std::filesystem::path(config_.mmap_filepath).parent_path().empty()
                 ? std::filesystem::path(".")
                 : std::filesystem::path(config_.mmap_filepath).parent_path(),
             error)) {
        const auto name = entry.path().filename().string();
        const auto base =
            std::filesystem::path(config_.mmap_filepath).filename().string() +
            ".segment.";
        if (name.rfind(base, 0) == 0) {
            try {
                index = std::max(index, static_cast<std::size_t>(
                                            std::stoull(name.substr(base.size())) + 1));
            } catch (...) {
            }
        }
    }
    std::ostringstream suffix;
    suffix << ".segment." << std::setw(12) << std::setfill('0') << index;
    std::filesystem::rename(config_.mmap_filepath,
                            config_.mmap_filepath + suffix.str(), error);
    if (error)
        return false;
    mmap_sink_ = std::make_unique<MmapAppendWriter>(
        config_.mmap_filepath, config_.mmap_initial_capacity_bytes);
    if (!mmap_sink_->is_open())
        return false;
    std::vector<std::filesystem::path> segments;
    const auto directory =
        std::filesystem::path(config_.mmap_filepath).parent_path().empty()
            ? std::filesystem::path(".")
            : std::filesystem::path(config_.mmap_filepath).parent_path();
    const auto base =
        std::filesystem::path(config_.mmap_filepath).filename().string() +
        ".segment.";
    for (const auto &entry :
         std::filesystem::directory_iterator(directory, error)) {
        if (entry.path().filename().string().rfind(base, 0) == 0)
            segments.push_back(entry.path());
    }
    std::sort(segments.begin(), segments.end());
    while (segments.size() > config_.journal_retention_segments) {
        std::filesystem::remove(segments.front(), error);
        segments.erase(segments.begin());
    }
    return true;
}

// Publish archived events over UDP without introducing batching or
// backpressure.
void BookPublisher::run_multicast_loop() {
    ThreadUtils::pin_current_thread(config_.multicast_core_id);

    BookEvent ev;
    while (running_.load(std::memory_order_relaxed) ||
           multicast_ring_.size_approx() != 0) {
        multicast_inflight_.store(true, std::memory_order_release);
        if (!multicast_ring_.try_pop(ev)) {
            multicast_inflight_.store(false, std::memory_order_release);
            if (config_.idle_sleep_ns > 0) {
                std::this_thread::sleep_for(
                    std::chrono::nanoseconds(config_.idle_sleep_ns));
            }
            continue;
        }

        if (udp_sink_->send(ev)) {
            datagrams_sent_.fetch_add(1, std::memory_order_relaxed);
        } else {
            udp_send_failures_.fetch_add(1, std::memory_order_relaxed);
        }
        multicast_inflight_.store(false, std::memory_order_release);
    }
}

void BookPublisher::drain_and_stop(std::chrono::milliseconds timeout) {
    (void)wait_until_idle(timeout);
    stop();
}

bool BookPublisher::wait_until_idle(std::chrono::milliseconds timeout) const {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (channel_.size_approx() == 0 && multicast_ring_.size_approx() == 0 &&
            !archiver_inflight_.load(std::memory_order_acquire) &&
            !multicast_inflight_.load(std::memory_order_acquire))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

BookPublisher::Stats BookPublisher::stats() const {
    Stats s{};
    s.events_archived = events_archived_.load(std::memory_order_relaxed);
    s.events_forwarded = events_forwarded_.load(std::memory_order_relaxed);
    s.mmap_events_written =
        mmap_sink_ == nullptr ? 0 : mmap_sink_->events_written();
    s.engine_ring_drops = channel_.dropped_events();
    s.publication_stream_compromised = channel_.compromised();
    s.multicast_ring_drops =
        multicast_ring_drops_.load(std::memory_order_relaxed);
    s.datagrams_sent = datagrams_sent_.load(std::memory_order_relaxed);
    s.udp_send_failures = udp_send_failures_.load(std::memory_order_relaxed);
    s.journal_write_failures =
        journal_write_failures_.load(std::memory_order_relaxed);
    if (config_.metrics != nullptr) {
        config_.metrics->set_publication(
            s.events_archived, s.engine_ring_drops, s.multicast_ring_drops,
            s.udp_send_failures, s.publication_stream_compromised,
            s.journal_write_failures);
    }
    return s;
}

} // namespace core
