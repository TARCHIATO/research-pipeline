#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/BookPublisher.h"
#include "core/BookSnapshot.h"
#include "core/LobEngine.h"
#include "core/MmapAppendWriter.h"
#include "core/MmapEventReader.h"
#include "core/PublicationRing.h"
#include "core/SpscRingBuffer.h"
#include "net/SequenceTracker.h"

namespace {

void require(bool condition, const char *message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::abort();
    }
}

std::filesystem::path path_for(const char *name) {
#ifndef _WIN32
    const auto pid = static_cast<unsigned long long>(::getpid());
#else
    const auto pid = 0ULL;
#endif
    return std::filesystem::temp_directory_path() /
           (std::string("lob_correctness_") + name + "_" + std::to_string(pid));
}

BookEvent event(uint64_t sequence, BookEventType type, uint64_t order_id = 42,
                uint64_t shares = 100) {
    BookEvent value{};
    value.seq_no = sequence;
    value.type = type;
    value.order_id = order_id;
    value.shares = shares;
    value.side = 'B';
    value.price = 12345;
    const char symbol[8] = {'A', 'B', 'C', ' ', ' ', ' ', ' ', ' '};
    std::memcpy(value.stock, symbol, sizeof(symbol));
    return value;
}

void write_events(const std::filesystem::path &path,
                  const std::vector<BookEvent> &events) {
    core::MmapAppendWriter writer(path.string(), 4096);
    require(writer.is_open(), "journal writer did not open");
    require(writer.append_batch(events.data(), events.size()),
            "journal append failed");
}

void test_snapshot_boundary_and_restart() {
    const auto journal = path_for("boundary.journal");
    const auto snapshot = path_for("boundary.snapshot");
    const char symbol[8] = {'A', 'B', 'C', ' ', ' ', ' ', ' ', ' '};

    LobEngine before(32, 64, nullptr);
    before.on_add_order(42, 'B', 100, symbol, 12345);
    require(core::BookSnapshotFile::write(snapshot.string(), before, 77),
            "snapshot write failed");
    write_events(journal, {event(77, BookEventType::ADD),
                           event(78, BookEventType::CANCEL, 42, 40)});

    LobEngine after(32, 64, nullptr);
    uint64_t restored_sequence = 0;
    require(core::BookSnapshotFile::restore(snapshot.string(), after,
                                            restored_sequence),
            "snapshot restore failed");
    require(restored_sequence == 77, "snapshot sequence changed during restore");

    core::JournalReplayStats stats{};
    require(core::JournalReplayer::replay(journal.string(), after,
                                          restored_sequence + 1, &stats),
            "restart journal replay failed");
    require(stats.first_sequence == 78 && stats.last_sequence == 78,
            "replay did not start exactly after snapshot boundary");
    require(stats.events_read == 1 && stats.events_applied == 1,
            "wrong number of post-snapshot events replayed");
    require(after.get_order_shares(42) == 60,
            "restart state does not match snapshot plus journal");

    uint64_t last_sequence = 0;
    bool has_events = false;
    require(core::journal_last_sequence(journal.string(), last_sequence,
                                        has_events) &&
                has_events && last_sequence == 78,
            "journal last sequence was not recovered");

    // Simulate the first live event after restart. The publisher must resume
    // at 79 rather than silently restarting the external event stream at 0.
    auto publication_channel = std::make_unique<core::PublicationChannel>();
    LobEngine live_after_restart(32, 64, publication_channel.get());
    const auto session = lob::domain::SessionId::from_text("SESSION001");
    const lob::domain::NormalizedEvent market_open{
        {{lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
          lob::domain::TradingDay{20260815}},
         lob::domain::FeedSequence{79},
         lob::domain::ExchangeTimestamp{1},
         std::nullopt,
         std::nullopt},
        lob::domain::SessionEvent{
            lob::domain::SessionEventCode::StartOfMarketHours}};
    require(live_after_restart.apply(market_open).status() ==
                lob::domain::TransitionStatus::Applied,
            "post-restart engine did not become valid");
    core::BookPublisher::Config publisher_config;
    publisher_config.mmap_filepath = journal.string();
    publisher_config.mmap_initial_capacity_bytes = 4096;
    publisher_config.initial_sequence = last_sequence + 1;
    publisher_config.multicast_group = "239.255.0.1";
    publisher_config.multicast_port = 30399;
    publisher_config.idle_sleep_ns = 1000;
    core::BookPublisher::Stats publication_stats;
    {
        core::BookPublisher publisher(*publication_channel, publisher_config);
        publisher.start();
        live_after_restart.on_add_order(9001, 'B', 25, symbol, 12345);
        publisher.drain_and_stop();
        publication_stats = publisher.stats();
    }
    require(publication_stats.events_archived == 1,
            "post-restart event was not durably archived");
    require(
        core::journal_last_sequence(journal.string(), last_sequence,
                                    has_events) &&
            has_events && last_sequence == 79,
        "post-restart journal sequence did not continue at snapshot boundary");

    std::filesystem::remove(journal);
    std::filesystem::remove(snapshot);
}

void test_truncated_and_non_contiguous_journal() {
    const auto truncated = path_for("truncated.journal");
    write_events(truncated, {event(0, BookEventType::ADD)});
    const auto original_size = std::filesystem::file_size(truncated);
    require(original_size > sizeof(core::PublicationFileHeader),
            "test journal unexpectedly contains no event");
    std::filesystem::resize_file(truncated, original_size - 1);
    uint64_t callbacks = 0;
    require(!core::MmapEventReader::for_each(truncated,
                                             [&](const BookEvent &) {
                                                 ++callbacks;
                                                 return true;
                                             }),
            "truncated journal accepted");
    require(callbacks == 0, "truncated journal delivered a partial event");
    std::filesystem::remove(truncated);

    const auto non_contiguous = path_for("noncontiguous.journal");
    write_events(non_contiguous, {event(10, BookEventType::ADD),
                                  event(12, BookEventType::CANCEL)});
    callbacks = 0;
    require(!core::MmapEventReader::for_each(
                non_contiguous,
                [&](const BookEvent &) {
                    ++callbacks;
                    return true;
                },
                10),
            "non-contiguous journal accepted");
    require(callbacks == 1,
            "non-contiguous journal did not fail at the missing sequence");
    std::filesystem::remove(non_contiguous);
}

void test_disk_failure_is_visible() {
    const auto impossible = std::filesystem::temp_directory_path() /
                            "lob_correctness_missing_parent" / "events.journal";
    core::MmapAppendWriter writer(impossible.string(), 4096);
    BookEvent value = event(0, BookEventType::ADD);
    require(!writer.is_open(), "journal opened through an unavailable directory");
    require(!writer.append_batch(&value, 1),
            "append succeeded after disk open failure");
}

void test_publication_only_mode_does_not_create_legacy_journal() {
    const auto journal = path_for("publication-only.journal");
    std::filesystem::remove(journal);
    auto publication_channel = std::make_unique<core::PublicationChannel>();
    core::BookPublisher::Config config;
    config.archive_enabled = false;
    config.mmap_filepath = journal.string();
    config.multicast_group = "239.255.0.1";
    config.multicast_port = 30400;
    config.idle_sleep_ns = 1000;

    core::BookPublisher publisher(*publication_channel, config);
    publisher.start();
    require(publication_channel->try_publish(event(0, BookEventType::ADD)),
            "publication-only input was rejected");
    publisher.drain_and_stop();
    const auto stats = publisher.stats();
    require(stats.events_forwarded == 1,
            "publication-only event was not forwarded");
    require(stats.events_archived == 0 && stats.mmap_events_written == 0,
            "publication-only mode reported legacy persistence");
    require(stats.journal_write_failures == 0,
            "publication-only mode attempted a legacy journal write");
    require(!std::filesystem::exists(journal),
            "publication-only mode created a legacy journal");
}

struct Recovery final : net::IGapRecoveryClient {
    bool succeed = false;
    uint64_t calls = 0;
    uint64_t from = 0;
    uint64_t count = 0;
    uint64_t delivered = 0;

    bool request_replay(std::string_view, uint64_t first, uint64_t missing,
                        const net::ReplayMessageHandler &handler) override {
        ++calls;
        from = first;
        count = missing;
        if (!succeed)
            return false;
        for (uint64_t sequence = first; sequence < first + missing; ++sequence) {
            const uint8_t byte = 'Z';
            handler(sequence, &byte, 1);
            ++delivered;
        }
        return true;
    }
};

void test_gap_recovery_duplicates_and_resume() {
    Recovery recovery;
    net::SequenceTracker tracker(recovery);
    std::vector<uint64_t> replayed;
    net::ReplayMessageHandler handler = [&](uint64_t sequence, const uint8_t *,
                                            uint16_t) {
        replayed.push_back(sequence);
        return true;
    };

    require(tracker.on_message("SESSION", 10, handler) ==
                net::SequenceEvent::IN_ORDER,
            "initial sequence was not accepted");
    require(tracker.on_message("SESSION", 12, handler) ==
                net::SequenceEvent::GAP_DETECTED,
            "unrecoverable gap was not detected");
    require(recovery.calls == 1 && recovery.from == 11 && recovery.count == 1,
            "unrecoverable recovery request was incorrect");
    require(tracker.on_message("SESSION", 13, handler) ==
                net::SequenceEvent::IN_ORDER,
            "tracker did not resume after an unrecoverable gap");

    Recovery recovered;
    recovered.succeed = true;
    net::SequenceTracker recovered_tracker(recovered);
    require(recovered_tracker.on_message("SESSION", 10, handler) ==
                net::SequenceEvent::IN_ORDER,
            "recovery tracker initial sequence failed");
    require(recovered_tracker.on_message("SESSION", 12, handler) ==
                net::SequenceEvent::GAP_RECOVERED,
            "recoverable gap was not recovered");
    require(replayed.back() == 11 && recovered.delivered == 1,
            "recovered message was not delivered exactly once");
    require(recovered_tracker.on_message("SESSION", 11, handler) ==
                net::SequenceEvent::DUPLICATE,
            "duplicate recovered message was accepted");
    require(recovered_tracker.on_message("SESSION", 12, handler) ==
                net::SequenceEvent::DUPLICATE,
            "duplicate live message after recovery was accepted");
    require(recovered_tracker.on_message("SESSION", 13, handler) ==
                net::SequenceEvent::IN_ORDER,
            "sequence did not resume after recovered gap");
}

void test_multiple_sessions_have_independent_sequences() {
    Recovery recovery;
    net::MultiSessionSequenceTracker tracker(recovery);
    require(tracker.on_message("A         ", 100) == net::SequenceEvent::IN_ORDER,
            "session A initial sequence failed");
    require(tracker.on_message("B         ", 1) == net::SequenceEvent::IN_ORDER,
            "session B initial sequence failed");
    require(tracker.on_message("A         ", 101) == net::SequenceEvent::IN_ORDER,
            "session A sequence was contaminated by B");
    require(tracker.on_message("B         ", 2) == net::SequenceEvent::IN_ORDER,
            "session B sequence was contaminated by A");
    const auto stats = tracker.aggregate_stats();
    require(tracker.session_count() == 2 && stats.in_order == 4 &&
                stats.gaps == 0,
            "mixed sessions did not maintain independent sequence spaces");
}

void test_ring_overflow_contract() {
    SpscRingBuffer<BookEvent, 4> ring;
    const BookEvent value = event(0, BookEventType::ADD);
    require(ring.try_push(value), "ring push 1 failed");
    require(ring.try_push(value), "ring push 2 failed");
    require(ring.try_push(value), "ring push 3 failed");
    require(!ring.try_push(value), "ring overflow was not reported");
    BookEvent output{};
    require(ring.try_pop(output), "ring did not pop after overflow");
    require(ring.try_push(value), "ring did not recover capacity after pop");
}

} // namespace

int main() {
    test_snapshot_boundary_and_restart();
    test_truncated_and_non_contiguous_journal();
    test_disk_failure_is_visible();
    test_publication_only_mode_does_not_create_legacy_journal();
    test_gap_recovery_duplicates_and_resume();
    test_multiple_sessions_have_independent_sequences();
    test_ring_overflow_contract();
    std::cout << "CORRECTNESS TESTS PASSED\n";
    return 0;
}
