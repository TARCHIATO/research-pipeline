#include <csignal>
#include <iostream>

#include "app/InterpretationClientConfig.h"
#include "app/InterpretationClientRuntime.h"

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void signal_handler(int) { stop_requested = 1; }

std::string json_escape(const std::string& value) {
    std::string result;
    result.reserve(value.size());
    for (const char byte : value) {
        if (byte == '\\' || byte == '"') result.push_back('\\');
        if (byte == '\n') {
            result += "\\n";
        } else if (byte == '\r') {
            result += "\\r";
        } else {
            result.push_back(byte);
        }
    }
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: lob-interpretation-client <config.conf>\n";
        return 64;
    }
    app::InterpretationClientConfig config;
    std::string error;
    if (!app::load_interpretation_client_config(argv[1], config, error)) {
        std::cerr << "{\"level\":\"ERROR\",\"event\":"
                     "\"interpretation_client_configuration_invalid\","
                     "\"detail\":\"" << json_escape(error) << "\"}\n";
        return 64;
    }
    stop_requested = 0;
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    return app::run_interpretation_client(
        config, [] { return stop_requested != 0; });
}
