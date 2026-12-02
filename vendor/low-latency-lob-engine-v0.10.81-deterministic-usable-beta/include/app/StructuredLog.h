#ifndef APP_STRUCTURED_LOG_H
#define APP_STRUCTURED_LOG_H

#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string_view>

namespace app {

class StructuredLog final {
public:
    enum class Level { INFO, WARN, ERROR };

    static void write(Level level, std::string_view event,
                      std::string_view detail = {}) {
        const char* name = level == Level::INFO ? "INFO" : level == Level::WARN ? "WARN" : "ERROR";
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::lock_guard<std::mutex> lock(mutex());
        std::cerr << "{\"ts_ms\":" << now << ",\"level\":\"" << name
                  << "\",\"event\":\"" << escape(event) << "\"";
        if (!detail.empty()) std::cerr << ",\"detail\":\"" << escape(detail) << "\"";
        std::cerr << "}\n";
    }

private:
    static std::mutex& mutex() {
        static std::mutex value;
        return value;
    }

    static std::string escape(std::string_view value) {
        std::string output;
        output.reserve(value.size());
        for (const char character : value) {
            if (character == '\\' || character == '"') output.push_back('\\');
            if (character == '\n') { output += "\\n"; continue; }
            output.push_back(character);
        }
        return output;
    }
};

} // namespace app

#endif
