#pragma once
#include "research/sha256.hpp"
#include <stdexcept>
namespace research::native_training {
using Digest = provenance::Digest;
struct FitProof final {
    std::uint32_t slot{};
    std::uint64_t samples{}, training_until{};
    Digest dataset{}, rows{}, model{}, source{}, build{};
};
struct FitView final {
    FitProof proof;
    std::string_view model;
};
inline std::string encode_fit(const FitProof& p, std::string_view model) {
    std::string b = "RPFI063\n";
    const auto put = [&](std::uint64_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            b.push_back(static_cast<char>((v >> (8 * i)) & 255U));
    };
    put(1, 4);
    put(p.slot, 4);
    put(p.samples, 8);
    put(p.training_until, 8);
    for (auto h : {p.dataset, p.rows, p.model, p.source, p.build})
        b.append(reinterpret_cast<const char*>(h.data()), 32);
    put(model.size(), 4);
    b.append(model);
    const auto hash = provenance::sha256(b);
    b.append(reinterpret_cast<const char*>(hash.data()), 32);
    return b;
}
inline FitView decode_fit(std::string_view b) {
    if (b.size() < 228 || b.size() > 16384 || !b.starts_with("RPFI063\n"))
        throw std::invalid_argument("fit063 envelope");
    std::size_t at = 8;
    const auto get = [&](unsigned n) {
        if (at + n > b.size())
            throw std::invalid_argument("fit063 size");
        std::uint64_t v{};
        for (unsigned i = 0; i < n; ++i)
            v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[at++])) << (8 * i);
        return v;
    };
    if (get(4) != 1)
        throw std::invalid_argument("fit063 schema");
    FitView v{};
    v.proof.slot = static_cast<std::uint32_t>(get(4));
    v.proof.samples = get(8);
    v.proof.training_until = get(8);
    for (auto p :
         {&v.proof.dataset, &v.proof.rows, &v.proof.model, &v.proof.source, &v.proof.build})
        for (auto& x : *p)
            x = static_cast<std::uint8_t>(get(1));
    const auto size = get(4);
    if (at + size + 32 != b.size() || size > 8192 || v.proof.slot >= 3 || v.proof.samples != 106800)
        throw std::invalid_argument("fit063 fields");
    v.model = b.substr(at, static_cast<std::size_t>(size));
    if (provenance::sha256(v.model) != v.proof.model || encode_fit(v.proof, v.model) != b)
        throw std::invalid_argument("fit063 binding");
    return v;
}
class Trainer;
class Fitted final {
    std::string bytes_;
    explicit Fitted(FitProof p, std::string_view model) : bytes_(encode_fit(p, model)) {}
    friend class Trainer;

  public:
    [[nodiscard]] std::string_view bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] FitView view() const {
        return decode_fit(bytes_);
    }
};
} // namespace research::native_training
