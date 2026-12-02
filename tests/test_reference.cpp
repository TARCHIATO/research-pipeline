#include "research/reference.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>
namespace {
using namespace research;
using namespace research::reference;
static_assert(!std::is_default_constructible_v<Frozen> && !std::is_aggregate_v<Frozen>);
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
Manifest fixture() {
    Manifest m{std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c'), 2048, {}};
    for (auto name : payload_names())
        m.files.push_back({name, std::string(64, 'd'), 1});
    return m;
}
void codec() {
    auto m = fixture();
    auto text = encode_manifest(m);
    CHECK(!text.empty());
    auto decoded = decode_manifest(text);
    CHECK(decoded);
    CHECK(decoded.value == m);
    for (std::size_t i = 0; i < text.size(); ++i)
        CHECK(!decode_manifest(std::string_view(text).substr(0, i)));
    CHECK(!decode_manifest(text + "\n"));
    CHECK(!decode_manifest(std::string(17000, 'x')));
    text[11] = '2';
    CHECK(!decode_manifest(text));
}
void paths() {
    auto m = fixture();
    for (const auto* name : {"../model", "/tmp/model", "signal/../signal.model", "", "unknown",
                             "bundle.manifest", "sealed.ok"}) {
        m = fixture();
        m.files[0].name = name;
        CHECK(encode_manifest(m).empty());
    }
    m = fixture();
    m.files[1] = m.files[0];
    CHECK(encode_manifest(m).empty());
    m = fixture();
    std::swap(m.files[0], m.files[1]);
    CHECK(encode_manifest(m).empty());
    m = fixture();
    m.files.pop_back();
    CHECK(encode_manifest(m).empty());
    m = fixture();
    m.files[0].size = 536870913;
    CHECK(encode_manifest(m).empty());
}
void metadata() {
    auto m = fixture();
    for (auto n : {0U, 1023U, 4097U}) {
        m.points = n;
        CHECK(encode_manifest(m).empty());
    }
    for (const auto* key :
         {"purpose offline_research_only", "selection predeclared_primary_not_best_test_cell",
          "quantiles diagnostics_only", "parameter_uncertainty unknown", "market_qualified false",
          "native_outbox_supported false"}) {
        auto text = encode_manifest(fixture());
        auto at = text.find(key);
        CHECK(at != std::string::npos);
        text[at] = 'X';
        CHECK(!decode_manifest(text));
    }
    auto t = encode_manifest(fixture());
    auto at = t.find("points 2048");
    t.replace(at, 11, "points 02048");
    CHECK(!decode_manifest(t));
    m = fixture();
    m.producer_source[0] = 'G';
    CHECK(encode_manifest(m).empty());
}
void domain() {
    bool refused = false;
    try {
        (void)load("/does-not-exist", std::string(64, 'a'), Use::live_trading);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    refused = false;
    try {
        (void)load("/does-not-exist", "", Use::offline_research);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    refused = false;
    try {
        (void)load("/does-not-exist", std::string(64, 'a'), static_cast<Use>(255));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::string g = argc > 1 ? argv[1] : "";
        if (g == "codec")
            codec();
        else if (g == "paths")
            paths();
        else if (g == "metadata")
            metadata();
        else if (g == "domain")
            domain();
        else
            return 2;
        std::cout << checks << " checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
