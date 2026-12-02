#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <dlfcn.h>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cxxabi.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

#include "core/IngestionPipeline.h"
#include "net/SequenceTracker.h"

namespace method_profile {

struct Event { void* function; uint64_t timestamp; bool enter; };
constexpr std::size_t EVENT_CAPACITY = 2'000'000;
static std::unique_ptr<Event[]> events;
static std::size_t event_count = 0;
static bool enabled = false;
static bool overflow = false;

static void record(void* function, bool enter) noexcept {
    if (!enabled) return;
    if (event_count < EVENT_CAPACITY) {
#if defined(__x86_64__) || defined(_M_X64)
        const uint64_t timestamp = __rdtsc();
#else
        const uint64_t timestamp = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
        events[event_count++] = {function, timestamp, enter};
    } else {
        overflow = true;
    }
}

} // namespace method_profile

extern "C" __attribute__((no_instrument_function)) void __cyg_profile_func_enter(void* function, void*) {
    method_profile::record(function, true);
}
extern "C" __attribute__((no_instrument_function)) void __cyg_profile_func_exit(void* function, void*) {
    method_profile::record(function, false);
}

namespace {
using Address = void*;
struct Node { uint64_t calls = 0, self = 0, total = 0; };
struct Edge { uint64_t calls = 0, total = 0; };
struct Frame { Address function; uint64_t start = 0, child = 0; };

std::string symbol(Address address) {
    Dl_info info{};
    if (dladdr(address, &info) == 0 || info.dli_sname == nullptr) return "[unknown]";
    int status = 0;
    std::unique_ptr<char, decltype(&std::free)> demangled(
        abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status), &std::free);
    return status == 0 && demangled ? demangled.get() : info.dli_sname;
}

bool matches(const std::string& name, const std::string& stage) {
    if (stage == "all") return true;
    if (stage == "parse") return name.find("PcapReader") != std::string::npos ||
        name.find("extract_udp_payload") != std::string::npos || name.find("for_each_mold") != std::string::npos;
    if (stage == "decode") return name.find("ItchDecoder") != std::string::npos;
    if (stage == "book-update") return name.find("LobEngine") != std::string::npos ||
        name.find("PriceBook") != std::string::npos || name.find("OrderMap") != std::string::npos ||
        name.find("OrderPool") != std::string::npos;
    if (stage == "publish") return name.find("publish_event") != std::string::npos ||
        name.find("Publication") != std::string::npos || name.find("BookPublisher") != std::string::npos;
    return false;
}

void print_report(const std::unordered_map<Address, Node>& nodes,
                  const std::unordered_map<uint64_t, Edge>&,
                  const std::string& stage, double cycles_per_ns) {
    std::vector<std::pair<Address, Node>> ranking(nodes.begin(), nodes.end());
    std::sort(ranking.begin(), ranking.end(), [](const auto& a, const auto& b) { return a.second.total > b.second.total; });
    std::cout << "\nMETHOD PROFILE — stage: " << stage << "\n"
              << "TSC frequency: " << std::fixed << std::setprecision(3) << cycles_per_ns << " cycles/ns\n\n"
              << "method                                                        calls       self       total          %\n"
              << "------------------------------------------------------------ ---------- ---------- ---------- ----------\n";
    uint64_t grand_total = 0;
    for (const auto& item : ranking) if (matches(symbol(item.first), stage)) grand_total += item.second.total;
    for (const auto& item : ranking) {
        const std::string name = symbol(item.first);
        if (!matches(name, stage)) continue;
        const Node& n = item.second;
        const double pct = grand_total ? 100.0 * static_cast<double>(n.total) / grand_total : 0.0;
        std::cout << std::left << std::setw(60) << name.substr(0, 59) << std::right
                  << std::setw(10) << n.calls << std::setw(10) << n.self / cycles_per_ns
                  << std::setw(10) << n.total / cycles_per_ns << std::setw(10) << std::setprecision(2) << pct << "\n";
    }
    std::cout << "\nCALL TREE (filtered methods are shown; totals are inclusive)\n";
    std::size_t shown = 0;
    for (const auto& item : ranking) {
        const std::string name = symbol(item.first);
        if (matches(name, stage)) {
            std::cout << "└── " << name << "  [" << item.second.total / cycles_per_ns << " ns, "
                      << item.second.calls << " calls]\n";
            if (++shown >= 40) break;
        }
    }
}
}

int main(int argc, char** argv) __attribute__((no_instrument_function));
int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: method_profile <capture.pcap> [all|parse|decode|book-update|publish]\n";
        return EXIT_FAILURE;
    }
    const std::string stage = argc == 3 ? argv[2] : "all";
    method_profile::events = std::make_unique<method_profile::Event[]>(method_profile::EVENT_CAPACITY);
    net::NullGapRecoveryClient recovery;
    LobEngine engine;
    protocol::StockDirectory directory;
    IngestionPipeline::ProfilingConfig config;
    config.enabled = false;
    config.print_final_report = false;
    IngestionPipeline pipeline(recovery, engine, directory, config);
    method_profile::enabled = true;
    try {
        pipeline.process_file(argv[1]);
    } catch (const std::exception& error) {
        method_profile::enabled = false;
        std::cerr << "method_profile: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
    method_profile::enabled = false;

    std::unordered_map<Address, Node> nodes;
    std::unordered_map<uint64_t, Edge> edges;
    std::vector<Frame> stack;
    for (std::size_t i = 0; i < method_profile::event_count; ++i) {
        const auto& event = method_profile::events[i];
        if (event.enter) {
            if (!stack.empty()) {
                const uint64_t key = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(stack.back().function)) >> 4) ^
                    (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(event.function)) << 32);
                edges[key].calls++;
            }
            stack.push_back({event.function, event.timestamp, 0});
        } else if (!stack.empty()) {
            auto frame = stack.back();
            stack.pop_back();
            if (frame.function != event.function) continue;
            const uint64_t duration = event.timestamp - frame.start;
            Node& node = nodes[frame.function];
            node.calls++; node.total += duration; node.self += duration - frame.child;
            if (!stack.empty()) stack.back().child += duration;
        }
    }
    const double cycles_per_ns = util::RdtscClock::cycles_per_ns();
    print_report(nodes, edges, stage, cycles_per_ns);
    std::cout << "\nPROFILE SUMMARY: events=" << method_profile::event_count
              << " messages=" << pipeline.stats().itch_messages_decoded
              << (method_profile::overflow ? " WARNING=event-buffer-overflow" : "") << "\n";
    return EXIT_SUCCESS;
}
