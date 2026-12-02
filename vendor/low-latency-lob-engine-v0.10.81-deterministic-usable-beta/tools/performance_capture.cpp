#include "core/BookPublisher.h"
#include "core/IngestionPipeline.h"
#include "core/LatencyProfiler.h"
#include "core/PublicationRing.h"
#include "utils/Rdtsc.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;

double percentile_ns(const core::LatencyProfiler::Snapshot& snapshot, double quantile) {
    if (snapshot.count == 0) return 0.0;
    const uint64_t rank = static_cast<uint64_t>(quantile * static_cast<double>(snapshot.count - 1));
    uint64_t cumulative = 0;
    for (std::size_t index = 0; index < snapshot.buckets.size(); ++index) {
        cumulative += snapshot.buckets[index];
        if (cumulative > rank) return index == 0 ? 1.0 : static_cast<double>(uint64_t{1} << index);
    }
    return static_cast<double>(uint64_t{1} << (snapshot.buckets.size() - 1));
}

double mean_ns(const core::LatencyProfiler::Snapshot& snapshot) {
    return snapshot.count == 0 ? 0.0 : util::RdtscClock::cycles_to_ns(snapshot.total_cycles) / snapshot.count;
}

int run(const std::string& capture, std::size_t order_capacity, std::size_t batch) {
    const auto journal = std::filesystem::temp_directory_path() /
        ("lob-performance-" + std::to_string(::getpid()) + ".events");
    std::error_code ignored;
    std::filesystem::remove(journal, ignored);
    core::latency_profiler().reset();
    core::latency_profiler().set_enabled(true);

    auto publication_channel = std::make_unique<core::PublicationChannel>();
    LobEngine engine(order_capacity, 1u << 20, publication_channel.get());
    core::Metrics metrics;
    core::BookPublisher::Config publisher_config;
    publisher_config.mmap_filepath = journal.string();
    publisher_config.mmap_initial_capacity_bytes = 64u * 1024u * 1024u;
    publisher_config.archive_batch_size = batch;
    publisher_config.multicast_group = "239.255.0.1";
    publisher_config.multicast_port = 30300;
    publisher_config.metrics = &metrics;
    core::BookPublisher publisher(*publication_channel, publisher_config);
    publisher.start();

    net::NullGapRecoveryClient recovery;
    protocol::StockDirectory directory;
    IngestionPipeline::ProfilingConfig profiling;
    profiling.enabled = true;
    profiling.print_final_report = false;
    profiling.report_stream = nullptr;
    IngestionPipeline pipeline(recovery, engine, directory, profiling);

    const auto start = Clock::now();
    const uint64_t messages = pipeline.process_file(capture);
    publisher.drain_and_stop(std::chrono::seconds(30));
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    const auto stats = publisher.stats();
    const auto parse = core::latency_profiler().snapshot(core::LatencyStage::PARSE);
    const auto decode = core::latency_profiler().snapshot(core::LatencyStage::DECODE);
    const auto book = core::latency_profiler().snapshot(core::LatencyStage::BOOK_UPDATE);
    const auto publish = core::latency_profiler().snapshot(core::LatencyStage::PUBLISH);

    std::cout << capture << ',' << order_capacity << ',' << batch << ','
              << pipeline.stats().packets_read << ',' << messages << ','
              << std::fixed << std::setprecision(6) << elapsed << ','
              << (elapsed > 0.0 ? static_cast<double>(messages) / elapsed : 0.0) << ','
              << mean_ns(parse) << ',' << percentile_ns(parse, .99) << ','
              << mean_ns(decode) << ',' << percentile_ns(decode, .99) << ','
              << mean_ns(book) << ',' << percentile_ns(book, .99) << ','
              << mean_ns(publish) << ',' << percentile_ns(publish, .99) << ','
              << (stats.events_archived != 0 ? elapsed * 1e9 / stats.events_archived : 0.0) << ','
              << stats.events_archived << '\n';
    if (stats.journal_write_failures != 0 || stats.events_archived > messages) return EXIT_FAILURE;
    std::filesystem::remove(journal, ignored);
    return EXIT_SUCCESS;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 4) {
        std::cerr << "Usage: performance_capture <capture.pcap> [order_capacity] [archive_batch_size]\n";
        return EXIT_FAILURE;
    }
    try {
        const std::size_t capacity = argc >= 3 ? std::stoull(argv[2]) : 1'000'000;
        const std::size_t batch = argc >= 4 ? std::stoull(argv[3]) : 256;
        if (capacity == 0 || batch == 0 || batch > 256) return EXIT_FAILURE;
        std::cout << "capture,order_capacity,archive_batch,packets,messages,elapsed_s,messages_per_s,"
                     "parse_mean_ns,parse_p99_ns,decode_inclusive_mean_ns,decode_inclusive_p99_ns,"
                     "book_mean_ns,book_p99_ns,publish_enqueue_mean_ns,publish_enqueue_p99_ns,"
                     "archive_wall_ns_per_event,events_archived\n";
        return run(argv[1], capacity, batch);
    } catch (const std::exception& error) {
        std::cerr << "performance_capture: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
