#include "MarketReplay.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>

namespace {

[[nodiscard]] bool parse_positive_size(
    const std::string_view text,
    std::size_t& value) noexcept {
    const auto result = std::from_chars(
        text.data(),
        text.data() + text.size(),
        value);
    return result.ec == std::errc{} &&
           result.ptr == text.data() + text.size() && value > 0U;
}

[[nodiscard]] bool parse_non_negative_double(
    const std::string_view text,
    double& value) {
    const std::string copy{text};
    char* end{};
    value = std::strtod(copy.c_str(), &end);
    return end == copy.c_str() + copy.size() && std::isfinite(value) &&
           value >= 0.0;
}

void print_usage() {
    std::cerr
        << "usage: fmd_market_replay INPUT.csv [--sample-stride N] "
           "[--max-robust-relative-error X]\n"
        << "       use '-' as INPUT.csv to read standard input\n";
}

void print_report(const macro_scale_bridge::replay::ReplayReport& report) {
    std::cout << std::setprecision(12)
              << "version=" << macro_scale_bridge::library_version() << '\n'
              << "rows=" << report.rows << '\n'
              << "accepted_ticks=" << report.accepted_ticks << '\n'
              << "rejected_ticks=" << report.rejected_ticks << '\n'
              << "ready_ticks=" << report.ready_ticks << '\n'
              << "not_ready_ticks=" << report.not_ready_ticks << '\n'
              << "gap_resets=" << report.gap_resets << '\n'
              << "parity_failures=" << report.parity_failures << '\n'
              << "robust_samples=" << report.robust_samples << '\n'
              << "mean_robust_relative_error="
              << report.mean_robust_relative_error << '\n'
              << "worst_robust_relative_error="
              << report.worst_robust_relative_error << '\n'
              << "long_signals=" << report.long_signals << '\n'
              << "short_signals=" << report.short_signals << '\n'
              << "noise_signals=" << report.noise_signals << '\n'
              << "buy_volatility_signals="
              << report.buy_volatility_signals << '\n'
              << "sell_volatility_signals="
              << report.sell_volatility_signals << '\n'
              << "neutral_volatility_signals="
              << report.neutral_volatility_signals << '\n'
              << "verdict=" << (report.qualified ? "PASS" : "FAIL") << '\n';
}

[[nodiscard]] int run(const int argc, const char* const argv[]) {
    if (argc < 2) {
        print_usage();
        return EXIT_FAILURE;
    }

    macro_scale_bridge::replay::ReplayConfig config{};
    for (int index = 2; index < argc; index += 2) {
        if (index + 1 >= argc) {
            print_usage();
            return EXIT_FAILURE;
        }
        const std::string_view option{argv[index]};
        const std::string_view value{argv[index + 1]};
        if (option == "--sample-stride") {
            if (!parse_positive_size(value, config.robust_sample_stride)) {
                print_usage();
                return EXIT_FAILURE;
            }
        } else if (option == "--max-robust-relative-error") {
            if (!parse_non_negative_double(
                    value,
                    config.maximum_robust_relative_error)) {
                print_usage();
                return EXIT_FAILURE;
            }
        } else {
            print_usage();
            return EXIT_FAILURE;
        }
    }

    const std::string_view input_path{argv[1]};
    if (input_path == "-") {
        const auto report =
            macro_scale_bridge::replay::run_market_replay(std::cin, config);
        print_report(report);
        return report.qualified ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    std::ifstream input{argv[1]};
    if (!input) {
        std::cerr << "error: unable to open replay file: " << input_path << '\n';
        return EXIT_FAILURE;
    }
    const auto report =
        macro_scale_bridge::replay::run_market_replay(input, config);
    print_report(report);
    return report.qualified ? EXIT_SUCCESS : EXIT_FAILURE;
}

}  // namespace

int main(const int argc, const char* const argv[]) noexcept {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "market replay error: " << error.what() << '\n';
    } catch (...) {
        std::cerr << "market replay error: unknown exception\n";
    }
    return EXIT_FAILURE;
}
