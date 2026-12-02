#include <cstdlib>
#include <chrono>
#include <iostream>
#include <string>

#include "core/IngestionPipeline.h"
#include "net/SequenceTracker.h"
#ifdef METHOD_PROFILE_ENABLED
#include "core/MethodTrace.h"
#endif

int main(int argc, char** argv) {
    if (argc < 2 || argc > 6) {
        std::cerr << "Usage: latency_profile <capture.pcap> [periodic_messages] [repeat] [method_stage]\n";
        return EXIT_FAILURE;
    }

    const uint64_t repeat = argc >= 4 ? std::stoull(argv[3]) : 1;
#ifdef METHOD_PROFILE_ENABLED
    const std::string method_stage = argc >= 5 ? argv[4] : "all";
    const uint64_t warmup = argc >= 6 ? std::stoull(argv[5]) : 1;
#endif
    net::NullGapRecoveryClient recovery;
    LobEngine engine;
    protocol::StockDirectory directory;
    IngestionPipeline::ProfilingConfig config;
    config.enabled = true;
    if (argc >= 3) config.periodic_report_messages = std::stoull(argv[2]);
    if (repeat > 1) {
        config.print_final_report = false;
        config.report_stream = nullptr;
    }
#ifdef METHOD_PROFILE_ENABLED
    config.print_final_report = false;
    config.report_stream = nullptr;
    core::method_trace::enabled = false;
    for (uint64_t i = 0; i < warmup; ++i) {
        IngestionPipeline warmup_pipeline(recovery, engine, directory, config);
        warmup_pipeline.process_file(argv[1]);
    }
    core::method_trace::stat_count = 0;
    core::method_trace::edge_count = 0;
    core::method_trace::stats[0] = {};
    core::method_trace::edges[0] = {};
    core::method_trace::enabled = true;
#endif

    try {
        uint64_t decoded = 0;
        IngestionPipeline::Stats final_stats{};
        const auto wall_start = std::chrono::steady_clock::now();
        for (uint64_t iteration = 0; iteration < repeat; ++iteration) {
            IngestionPipeline pipeline(recovery, engine, directory, config);
            decoded += pipeline.process_file(argv[1]);
            final_stats = pipeline.stats();
        }
        const double elapsed_seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - wall_start).count();
        std::cout << "\n[PROFILE SUMMARY]\n"
                  << "  packets=" << final_stats.packets_read
                  << " messages=" << decoded
                  << " malformed=" << final_stats.mold_packets_malformed
                  << " itch_malformed=" << final_stats.itch_messages_malformed
                  << " skipped_after_gap=" << final_stats.messages_skipped_after_gap
                  << " skipped_invalid_state=" << final_stats.messages_skipped_invalid_state
                  << " gaps=" << final_stats.sequence.gaps
                  << " duplicates=" << final_stats.sequence.duplicates
                  << "\n  elapsed_seconds=" << elapsed_seconds
                  << " messages_per_second=" << (elapsed_seconds > 0.0
                      ? static_cast<double>(decoded) / elapsed_seconds : 0.0)
                  << " mean_message_ns=" << (decoded > 0 && elapsed_seconds > 0.0
                      ? elapsed_seconds * 1e9 / static_cast<double>(decoded) : 0.0)
                  << "\n";
    } catch (const std::exception& error) {
        std::cerr << "latency_profile: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
#ifdef METHOD_PROFILE_ENABLED
    core::method_trace::enabled = false;
    core::method_trace::report(std::cout, method_stage);
#endif
    return EXIT_SUCCESS;
}
