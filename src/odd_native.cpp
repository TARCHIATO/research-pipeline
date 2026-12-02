#include "research/odd_native.hpp"
#include <algorithm>
#include <stdexcept>
namespace research::odd_native {
Binding prepare(std::string_view wrapper, Time epoch) {
    const auto m = odd_forecast::decode(wrapper);
    if (!m || m.value.config.version != 72)
        throw std::invalid_argument("odd native canonical version72 required");
    const auto payload = learning::encode_model(m.value);
    if (payload.empty() || payload.size() > native_forecast::maximum_model_bytes)
        throw std::invalid_argument("odd native payload bound");
    Binding b{};
    b.wrapper = provenance::sha256(wrapper);
    b.payload = provenance::sha256(payload);
    b.forecast.enabled = true;
    b.forecast.model_size = static_cast<std::uint16_t>(payload.size());
    std::copy(payload.begin(), payload.end(), b.forecast.model.begin());
    native_actor::Config actor{};
    actor.policy = native_actor::Policy::learned;
    actor.epoch = epoch;
    actor.forecast = b.forecast;
    const auto source = native_actor::source_profile(actor);
    if (source.account.published_forecast.model_sha256 != b.payload ||
        source.account.published_forecast.model_version != 72 ||
        source.account.published_forecast.allow_zero_reference)
        throw std::invalid_argument("odd native publication binding");
    return b;
}
} // namespace research::odd_native
