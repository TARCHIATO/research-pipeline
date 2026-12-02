#include <cassert>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

#include "net/UnixInterpretationControlTransport.h"

namespace {

using namespace core::interpretation;
using namespace net;

std::string test_path() {
    return (std::filesystem::temp_directory_path() /
            ("lob-interpretation-control-" + std::to_string(::getpid()) +
             ".sock"))
        .string();
}

void test_private_control_round_trip() {
    const auto path = test_path();
    UnixInterpretationControlServer server({path, 0600, 4096});
    assert(server.open());

    struct Results final {
        bool connected = false;
        std::optional<InterpretationControlResponse> ping;
        std::optional<InterpretationControlResponse> resync;
        std::optional<InterpretationControlResponse> acknowledge;
    } results;
    std::atomic_bool done{false};
    std::thread client_thread([&] {
        UnixInterpretationControlClient client({path});
        results.connected = client.connect();
        if (!results.connected) {
            done.store(true, std::memory_order_release);
            return;
        }
        InterpretationControlRequest ping{};
        ping.request_id = 1;
        results.ping = client.request(ping, 1000);

        InterpretationControlRequest resync{};
        resync.request_id = 2;
        resync.kind = ControlRequestKind::RequestResynchronization;
        resync.last_kinetic_sequence = 41;
        results.resync = client.request(resync, 1000);

        InterpretationControlRequest acknowledge{};
        acknowledge.request_id = 3;
        acknowledge.kind = ControlRequestKind::Acknowledge;
        acknowledge.last_kinetic_sequence = 41;
        results.acknowledge = client.request(acknowledge, 1000);
        done.store(true, std::memory_order_release);
    });

    const auto handler = [&](const InterpretationControlRequest& request)
        -> std::optional<InterpretationControlResponse> {
        InterpretationControlResponse response{};
        response.request_id = request.request_id;
        response.server_kinetic_sequence = 50;
        if (request.kind == ControlRequestKind::RequestResynchronization) {
            response.status = ControlResponseStatus::ResyncRequired;
            response.resync_required = true;
        } else if (request.kind == ControlRequestKind::Acknowledge) {
            response.acknowledged_kinetic_sequence = request.last_kinetic_sequence;
        }
        return response;
    };
    for (std::size_t attempt = 0; attempt < 100'000 &&
         !done.load(std::memory_order_acquire); ++attempt) {
        assert(server.service(handler));
        std::this_thread::yield();
    }
    client_thread.join();

    assert(results.connected && results.ping && results.resync &&
           results.acknowledge);
    assert(results.ping->request_id == 1 &&
           results.ping->status == ControlResponseStatus::Ok &&
           results.ping->server_kinetic_sequence == 50);
    assert(results.resync->request_id == 2 &&
           results.resync->status == ControlResponseStatus::ResyncRequired &&
           results.resync->resync_required);
    assert(results.acknowledge->request_id == 3 &&
           results.acknowledge->acknowledged_kinetic_sequence == 41);
    assert(server.stats().requests_received == 3 &&
           server.stats().responses_sent == 3 &&
           server.stats().malformed_requests == 0);

    struct stat metadata {};
    assert(::stat(path.c_str(), &metadata) == 0);
    assert((metadata.st_mode & 0777) == 0600);
    server.close();
    assert(::stat(path.c_str(), &metadata) != 0);
}

void test_invalid_control_inputs_fail_closed() {
    const auto path = test_path();
    UnixInterpretationControlServer server({path, 0600, 8});
    assert(!server.open());
    assert(server.last_error_code() == UnixControlError::Backpressure);

    UnixInterpretationControlServer invalid_path({"", 0600, 4096});
    assert(!invalid_path.open());
    assert(invalid_path.last_error_code() == UnixControlError::InvalidPath);
}

}  // namespace

int main() {
    test_private_control_round_trip();
    test_invalid_control_inputs_fail_closed();
    return 0;
}
