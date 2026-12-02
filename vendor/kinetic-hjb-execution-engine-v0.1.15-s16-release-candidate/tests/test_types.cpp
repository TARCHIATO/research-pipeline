#include "kinetic_hjb/types.hpp"
#include "kinetic_hjb/version.hpp"

#include <bit>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {

int failures = 0;

double quiet_nan() {
    std::uint64_t bits = UINT64_C(0x7ff8000000000000);
    __asm__ __volatile__("" : "+r"(bits));
    return std::bit_cast<double>(bits);
}

void expect(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

template <typename Function>
void expect_invalid_argument(Function&& function, std::string_view message) {
    try {
        function();
        expect(false, message);
    } catch (const std::invalid_argument&) {
    } catch (...) {
        expect(false, "validation threw the wrong exception type");
    }
}

kinetic_hjb::EngineConfig valid_config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 0.25,
        .alpha = 0.5,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 300.0,
        .terminal_penalty = 2.0,
        .rho_min = 1.0e-6,
        .eta_min = 1.0e-5,
        .eta_max = 1.0e3,
    };
}

void test_layout() {
    expect(sizeof(kinetic_hjb::KineticState) == 64, "KineticState must occupy one cache-line");
    expect(alignof(kinetic_hjb::KineticState) == 64, "KineticState must be cache-line aligned");
}

void test_bitwise_finite_check() {
    using kinetic_hjb::detail::is_finite;
    const double positive_infinity = std::bit_cast<double>(UINT64_C(0x7ff0000000000000));
    const double negative_infinity = std::bit_cast<double>(UINT64_C(0xfff0000000000000));
    const double nan = quiet_nan();
    expect(is_finite(0.0), "zero is finite");
    expect(is_finite(-1.0), "negative finite value is finite");
    expect(!is_finite(positive_infinity), "infinity is rejected");
    expect(!is_finite(negative_infinity), "negative infinity is rejected");
    expect(!is_finite(nan), "NaN is rejected");
}

void test_valid_config() {
    const auto config = valid_config();
    config.validate();
}

void test_invalid_config() {
    auto config = valid_config();
    config.eta_0 = 0.0;
    expect_invalid_argument([&] { config.validate(); }, "zero eta_0 must be rejected");

    config = valid_config();
    config.alpha = -0.1;
    expect_invalid_argument([&] { config.validate(); }, "negative alpha must be rejected");

    config = valid_config();
    config.eta_min = config.eta_max + 1.0;
    expect_invalid_argument([&] { config.validate(); }, "reversed eta bounds must be rejected");

    config = valid_config();
    config.terminal_penalty = quiet_nan();
    expect_invalid_argument([&] { config.validate(); }, "NaN terminal penalty must be rejected");

    config = valid_config();
    config.timestamp_policy = static_cast<kinetic_hjb::TimestampPolicy>(255);
    expect_invalid_argument([&] { config.validate(); },
                            "unknown timestamp policy must be rejected");
}

void test_update_result_names() {
    using kinetic_hjb::UpdateResult;
    expect(kinetic_hjb::to_string(UpdateResult::published) == "published",
           "published result has a stable diagnostic name");
    expect(kinetic_hjb::to_string(UpdateResult::expired_state) == "expired_state",
           "expired result has a stable diagnostic name");
    expect(kinetic_hjb::to_string(static_cast<UpdateResult>(255)) == "unknown",
           "unknown result values have a safe diagnostic name");
}

void test_version_contract() {
    expect(kinetic_hjb::version::major == 0, "major version is exported");
    expect(kinetic_hjb::version::minor == 1, "minor version is exported");
    expect(kinetic_hjb::version::patch == 15, "patch version is exported");
    expect(kinetic_hjb::version::string == "0.1.15", "string version is exported");
}

} // namespace

int main() {
    test_layout();
    test_bitwise_finite_check();
    test_valid_config();
    test_invalid_config();
    test_update_result_names();
    test_version_contract();

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "all tests passed\n";
    return EXIT_SUCCESS;
}
