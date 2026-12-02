#include <cassert>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "core/BookSnapshot.h"
#include "core/MmapAppendWriter.h"
#include "core/MmapEventReader.h"
#include "core/Metrics.h"
#include "net/SoupTcpRecoveryClient.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
std::filesystem::path temp_path(const char* suffix) {
    return std::filesystem::temp_directory_path() /
           (std::string("lob_engine_") + suffix + "_" + std::to_string(::getpid()));
}

#ifndef _WIN32
bool read_exact(int fd, void* destination, std::size_t size) {
    auto* bytes = static_cast<unsigned char*>(destination);
    while (size != 0) {
        const ssize_t result = ::recv(fd, bytes, size, 0);
        if (result <= 0) return false;
        bytes += result;
        size -= static_cast<std::size_t>(result);
    }
    return true;
}

bool send_packet(int fd, const std::string& payload) {
    const uint16_t length = htons(static_cast<uint16_t>(payload.size()));
    return ::send(fd, &length, sizeof(length), 0) == sizeof(length) &&
           ::send(fd, payload.data(), payload.size(), 0) ==
               static_cast<ssize_t>(payload.size());
}

void test_soup_tcp() {
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(listener);
        return; // Some restricted CI sandboxes disable local sockets.
    }
    socklen_t address_size = sizeof(address);
    assert(::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &address_size) == 0);
    assert(::listen(listener, 1) == 0);

    bool server_ok = false;
    std::thread server([&] {
        const int connection = ::accept(listener, nullptr, nullptr);
        if (connection < 0) return;
        uint16_t network_length = 0;
        std::string login;
        if (read_exact(connection, &network_length, sizeof(network_length))) {
            login.resize(ntohs(network_length));
            server_ok = read_exact(connection, login.data(), login.size());
        }
        server_ok = server_ok && login.size() == 38 && login[0] == 'L';
        server_ok = server_ok && send_packet(connection, "ASESSION001" "        11\n");
        server_ok = server_ok && send_packet(connection, "Sab1\n");
        server_ok = server_ok && send_packet(connection, "Sxy2\n");
        ::close(connection);
    });

    net::SoupTcpRecoveryClient client({"127.0.0.1", ntohs(address.sin_port),
                                       "user", "password"});
    std::vector<std::string> messages;
    const bool recovered = client.request_replay(
        "SESSION001", 11, 2,
        [&](uint64_t sequence, const uint8_t* data, uint16_t length) {
            assert(sequence == 11 + messages.size());
            messages.emplace_back(reinterpret_cast<const char*>(data), length);
            return true;
        });
    server.join();
    ::close(listener);
    assert(recovered && server_ok);
    assert((messages == std::vector<std::string>{"ab1", "xy2"}));
}
#endif

void test_snapshot_and_journal() {
    const auto snapshot = temp_path("snapshot.bin");
    const auto journal = temp_path("journal.bin");
    LobEngine engine(16, 64, nullptr);
    const char symbol[8] = {'A', 'B', 'C', ' ', ' ', ' ', ' ', ' '};
    engine.on_add_order(42, 'B', 100, symbol, 12345);
    assert(core::BookSnapshotFile::write(snapshot.string(), engine, 77));

    LobEngine restored(16, 64, nullptr);
    uint64_t snapshot_sequence = 0;
    assert(core::BookSnapshotFile::restore(snapshot.string(), restored, snapshot_sequence));
    assert(snapshot_sequence == 77);
    assert(restored.get_best_bid(std::string_view(symbol, 8)) == 12345);
    assert(restored.get_order_shares(42) == 100);

    BookEvent add{};
    add.seq_no = 0;
    add.type = BookEventType::ADD;
    add.side = 'B';
    add.order_id = 7;
    add.shares = 10;
    add.price = 100;
    std::memcpy(add.stock, symbol, sizeof(symbol));
    BookEvent cancel = add;
    cancel.seq_no = 1;
    cancel.type = BookEventType::CANCEL;
    cancel.shares = 10;
    {
        core::MmapAppendWriter writer(journal.string(), 4096);
        assert(writer.is_open() && writer.append_batch(&add, 1));
        assert(writer.append_batch(&cancel, 1));
    }
    core::JournalReplayStats stats{};
    LobEngine replayed(16, 64, nullptr);
    assert(core::JournalReplayer::replay(journal.string(), replayed, 0, &stats));
    assert(stats.events_read == 2 && stats.events_applied == 2);
    assert(replayed.get_order_shares(7) == 0);
    std::filesystem::remove(snapshot);
    std::filesystem::remove(journal);
}

void test_metrics() {
    core::Metrics metrics;
    metrics.set_ingestion(10, 9, 1, 2, 3, 4, 2, 8, 1);
    metrics.set_recovery(1, 5, 2, 1, 3);
    metrics.set_channel_rebuild(4, 20, 3, 1);
    metrics.set_interpretation_control(7, 7, 6, 2, 1, 1, 0, 1, true);
    metrics.set_interpretation_replay(3, 2, 8, 8, 3, 3, 1, 0, 2, 2, 0,
                                      false);
    std::ostringstream output;
    metrics.render_prometheus(output);
    assert(output.str().find("lob_sequence_gaps_total 2") != std::string::npos);
    assert(output.str().find("lob_normalized_events_committed_total 8") !=
           std::string::npos);
    assert(output.str().find(
               "lob_normalized_event_persistence_failures_total 1") !=
           std::string::npos);
    assert(output.str().find("lob_recovery_pending_sessions 1") !=
           std::string::npos);
    assert(output.str().find("lob_recovery_retry_attempts_total 5") !=
           std::string::npos);
    assert(output.str().find("lob_recovery_budget_exhaustions_total 1") !=
           std::string::npos);
    assert(output.str().find("lob_channel_rebuild_packets_total 20") !=
           std::string::npos);
    assert(output.str().find("lob_channel_rebuild_commits_total 3") !=
           std::string::npos);
    assert(output.str().find("lob_interpretation_control_requests_total 7") !=
           std::string::npos);
    assert(output.str().find(
               "lob_interpretation_control_malformed_requests_total 1") !=
           std::string::npos);
    assert(output.str().find("lob_interpretation_control_client_connected 1") !=
           std::string::npos);
    assert(output.str().find("lob_interpretation_replay_requests_total 3") !=
           std::string::npos);
    assert(output.str().find("lob_interpretation_replay_unavailable_total 1") !=
           std::string::npos);
}
}

int main() {
#ifndef _WIN32
    test_soup_tcp();
#endif
    test_snapshot_and_journal();
    test_metrics();
    return 0;
}
