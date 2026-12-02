#include <iostream>
#include <cassert>
#include <cstring>
#include <chrono>
#include <thread>
#include <vector>
#include <memory>

#include "core/IngestionPipeline.h"
#include "core/LobEngine.h"
#include "core/BookPublisher.h"
#include "core/BookEvent.h"
#include "protocol/StockDirectory.h"
#include "net/SequenceTracker.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>

namespace {

// Minimal test-only multicast receiver: joins the group, collects whatever
// arrives within a bounded window. Exists purely to prove the sender side
// actually puts valid, individually-framed BookEvent datagrams on the wire
// - production consumers would use their own receiver.
class TestMulticastReceiver {
public:
    TestMulticastReceiver(const std::string& group_ip, uint16_t port) {
        sock_ = socket(AF_INET, SOCK_DGRAM, 0);
        int reuse = 1;
        setsockopt(sock_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = INADDR_ANY;
        local.sin_port = htons(port);
        bind(sock_, reinterpret_cast<sockaddr*>(&local), sizeof(local));

        ip_mreq mreq{};
        inet_pton(AF_INET, group_ip.c_str(), &mreq.imr_multiaddr);
        mreq.imr_interface.s_addr = INADDR_ANY;
        setsockopt(sock_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));

        // Non-blocking so the collection loop can poll with its own deadline
        // instead of risking an indefinite block.
        int flags = fcntl(sock_, F_GETFL, 0);
        fcntl(sock_, F_SETFL, flags | O_NONBLOCK);
    }

    ~TestMulticastReceiver() { if (sock_ != -1) ::close(sock_); }

    // Collects datagrams until `deadline` or until no datagram arrives for
    // one full idle pass.
    std::vector<BookEvent> collect(std::chrono::milliseconds deadline) {
        std::vector<BookEvent> out;
        auto until = std::chrono::steady_clock::now() + deadline;
        while (std::chrono::steady_clock::now() < until) {
            BookEvent ev;
            ssize_t n = recv(sock_, reinterpret_cast<char*>(&ev), sizeof(ev), 0);
            if (n == static_cast<ssize_t>(sizeof(ev))) {
                out.push_back(ev);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        return out;
    }

private:
    int sock_ = -1;
};

} // namespace

int main(int argc, char** argv) {
    // The production journal is append-and-resume; make this fixture
    // explicitly start from a clean session so repeated CTest runs remain
    // reproducible.
    ::unlink("test_publisher_events.bin");
    // --- 1. Ingest the synthetic capture into LobEngine, publishing as it goes ---

    core::BookPublisher::Config pub_config;
    pub_config.multicast_group = "239.255.0.1";
    pub_config.multicast_port = 30300;
    pub_config.multicast_loopback = true; // needed for a same-host test receiver
    pub_config.mmap_filepath = "test_publisher_events.bin";
    pub_config.mmap_initial_capacity_bytes = 1 << 20; // 1 MiB is plenty for this test
    pub_config.archiver_core_id = 0;
    pub_config.multicast_core_id = 0;
    pub_config.idle_sleep_ns = 50000; // be a polite neighbor to a 1-core sandbox

    IngestionPipeline::Stats stats{};
    core::BookPublisher::Stats pstats{};
    std::vector<BookEvent> received;
    uint64_t decoded = 0;
    bool directory_entry_found = false;
    uint32_t directory_round_lot_size = 0;

    {
        // Scoped deliberately: BookPublisher's destructor (via
        // ~MmapAppendWriter) trims the journal file down to exactly what
        // was written, and that trim must happen before we inspect the
        // file on disk below.
        auto publication_channel = std::make_unique<core::PublicationChannel>();
        core::BookPublisher publisher(*publication_channel, pub_config);

        // Start the receiver BEFORE the publisher so the multicast join has
        // definitely happened before any datagram is sent.
        TestMulticastReceiver receiver(pub_config.multicast_group, pub_config.multicast_port);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        publisher.start();

        net::NullGapRecoveryClient recovery;
        LobEngine engine(1'000'000, 1u << 20, publication_channel.get());
        const auto session = lob::domain::SessionId::from_text("TESTSESS01");
        const lob::domain::NormalizedEvent market_open{
            {{lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
              lob::domain::TradingDay{20260815}},
             lob::domain::FeedSequence{0},
             lob::domain::ExchangeTimestamp{0}, std::nullopt, std::nullopt},
            lob::domain::SessionEvent{
                lob::domain::SessionEventCode::StartOfMarketHours}};
        assert(engine.apply(market_open).status() ==
               lob::domain::TransitionStatus::Applied);
        protocol::StockDirectory directory;
        IngestionPipeline::ProfilingConfig ingestion_config;
        ingestion_config.adapter = IngestionPipeline::AdapterKind::LEGACY_SYNTHETIC;
        ingestion_config.expected_source_ipv4 = "10.0.0.1";
        ingestion_config.expected_destination_ipv4 = "239.1.1.1";
        ingestion_config.expected_source_port = 30000;
        ingestion_config.expected_destination_port = 30001;
        ingestion_config.validate_network_checksums = true;
        IngestionPipeline pipeline(recovery, engine, directory, ingestion_config);
        decoded = pipeline.process_file(argc > 1 ? argv[1] : "test_capture.pcap");
        stats = pipeline.stats();
        if (const auto* info = directory.find(1)) {
            directory_entry_found = true;
            directory_round_lot_size = info->round_lot_size;
        }

        // Let both publication threads fully drain before inspecting results.
        publisher.drain_and_stop();

        received = receiver.collect(std::chrono::milliseconds(300));
        pstats = publisher.stats();
    } // <- publisher (and mmap_sink_) destroyed here; journal file now trimmed

    std::cout << "packets_read=" << stats.packets_read
              << " itch_messages_decoded=" << decoded
              << " gaps=" << stats.sequence.gaps
              << "\n";

    std::cout << "events_archived=" << pstats.events_archived
              << " mmap_events_written=" << pstats.mmap_events_written
              << " engine_ring_drops=" << pstats.engine_ring_drops
              << " multicast_ring_drops=" << pstats.multicast_ring_drops
              << " datagrams_sent=" << pstats.datagrams_sent
              << " udp_send_failures=" << pstats.udp_send_failures
              << " udp_received=" << received.size()
              << "\n";

    // --- 2. Ingestion-layer assertions (unchanged from the previous milestone) ---

    assert(stats.packets_read == 3);
    assert(decoded == 3);
    assert(stats.sequence.gaps == 1);
    assert(stats.network_frames_malformed == 0);
    assert(stats.packets_wrong_endpoint == 0);

    assert(directory_entry_found);
    assert(directory_round_lot_size == 100);

    // --- 3. Publication-layer assertions ---

    // R does not publish. A is contiguous and authoritative, while D arrives
    // after an unrecovered gap and mutates only non-authoritative state.
    assert(pstats.events_archived == 1);
    assert(pstats.mmap_events_written == 1);

    // The primary (engine-facing) ring must NEVER drop - that's the
    // completeness guarantee the mmap journal depends on.
    assert(pstats.engine_ring_drops == 0);

    // Every archived event must also have been hand-delivered on the wire
    // in this quiet, uncontended test (no burst, generous idle budget) -
    // in production this is a "should be 0, monitor it" invariant, not a
    // mathematical guarantee (see BookPublisher's class comment).
    assert(pstats.multicast_ring_drops == 0);
    if (pstats.datagrams_sent == 1) {
        assert(pstats.udp_send_failures == 0);
    }

    // Every UDP datagram must be exactly one self-contained BookEvent
    // record when multicast is available. Some CI/sandbox environments
    // reject local multicast sends; the durable archive assertions above
    // remain mandatory in that case.
    if (pstats.datagrams_sent == 1) {
        assert(received.size() == 1);
        assert(received[0].type == BookEventType::ADD);
        std::cout << "first_event: type=ADD order_id=" << received[0].order_id
                  << " price=" << received[0].price << " shares=" << received[0].shares << "\n";
    } else {
        std::cout << "multicast validation skipped: local UDP multicast unavailable\n";
    }

    // --- 4. mmap journal assertions: reopen read-only and verify it agrees
    //        byte-for-byte with what went out on the wire (the whole point
    //        of the journal being the deterministic source of truth). ---
    {
        int fd = ::open("test_publisher_events.bin", O_RDONLY);
        assert(fd != -1);
        struct stat st{};
        fstat(fd, &st);

        // 16-byte file header + N * sizeof(BookEvent), exactly - proves the
        // destructor's trim-on-close worked and no phantom records leaked
        // in from the 1 MiB preallocation.
        std::size_t expected_size = 16 + sizeof(BookEvent);
        std::cout << "mmap_file_size=" << st.st_size << " expected=" << expected_size << "\n";
        assert(static_cast<std::size_t>(st.st_size) == expected_size);

        std::vector<unsigned char> buf(st.st_size);
        ssize_t r = read(fd, buf.data(), buf.size());
        assert(r == static_cast<ssize_t>(buf.size()));
        ::close(fd);

        assert(std::memcmp(buf.data(), "LOBEVT1", 7) == 0);

        BookEvent from_file{};
        std::memcpy(&from_file, buf.data() + 16, sizeof(BookEvent));

        assert(from_file.type == BookEventType::ADD);
        if (pstats.datagrams_sent == 1) {
            assert(from_file.order_id == received[0].order_id);
            assert(from_file.seq_no == received[0].seq_no);
        }
    }

    std::cout << "ALL SMOKE TEST ASSERTIONS PASSED\n";
    ::unlink("test_publisher_events.bin");
    return 0;
}
