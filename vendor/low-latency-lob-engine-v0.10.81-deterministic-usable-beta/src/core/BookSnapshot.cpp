#include "core/BookSnapshot.h"

#include <array>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <vector>

namespace core {
namespace {

#pragma pack(push, 1)
struct SnapshotHeader {
    char magic[8];
    uint32_t version;
    uint32_t header_size;
    uint64_t journal_sequence;
    uint32_t instrument_count;
    uint32_t order_count;
    uint64_t payload_bytes;
    uint64_t checksum;
};

struct SnapshotInstrument {
    uint16_t stock_id;
    uint16_t reserved;
    uint64_t ticker;
    char trading_state;
    uint8_t reserved_state[3];
    uint32_t last_trade_price;
    uint64_t cumulative_volume;
    uint32_t reserved_tail;
};

struct SnapshotOrder {
    uint64_t order_id;
    uint32_t price;
    uint32_t shares;
    uint16_t stock_id;
    char side;
    uint8_t reserved;
    uint32_t reserved_tail;
    std::array<char, 8> participant;
};
#pragma pack(pop)

static_assert(sizeof(SnapshotHeader) == 48);
static_assert(sizeof(SnapshotInstrument) == 32);
static_assert(sizeof(SnapshotOrder) == 32);

uint64_t fnv1a(const uint8_t* data, std::size_t size, uint64_t hash = 1469598103934665603ULL) {
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

} // namespace

bool BookSnapshotFile::write(const std::string& path, const LobEngine& engine,
                             uint64_t journal_sequence, std::size_t retention_count) {
    if (!engine.check_consistency().valid()) return false;

    std::vector<SnapshotInstrument> instruments;
    std::vector<SnapshotOrder> orders;
    instruments.reserve(engine.instrument_count());
    engine.for_each_snapshot_record(
        [&](const LobEngine::SnapshotInstrument& instrument) {
            instruments.push_back({instrument.stock_id, 0, instrument.ticker,
                                   instrument.trading_state, {}, instrument.last_trade_price,
                                   instrument.cumulative_volume, 0});
        },
        [&](const LobEngine::SnapshotOrder& order) {
            orders.push_back({order.order_id, order.price, order.shares,
                              order.stock_id, order.side, 0, 0,
                              order.participant});
        });

    SnapshotHeader header{};
    std::memcpy(header.magic, "LOBSNAP1", 8);
    header.version = 2;
    header.header_size = sizeof(SnapshotHeader);
    header.journal_sequence = journal_sequence;
    header.instrument_count = static_cast<uint32_t>(instruments.size());
    header.order_count = static_cast<uint32_t>(orders.size());
    header.payload_bytes = instruments.size() * sizeof(SnapshotInstrument) +
                           orders.size() * sizeof(SnapshotOrder);
    header.checksum = fnv1a(reinterpret_cast<const uint8_t*>(instruments.data()),
                            instruments.size() * sizeof(SnapshotInstrument));
    header.checksum = fnv1a(reinterpret_cast<const uint8_t*>(orders.data()),
                            orders.size() * sizeof(SnapshotOrder), header.checksum);

    const std::string temporary = path + ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(reinterpret_cast<const char*>(instruments.data()),
                 static_cast<std::streamsize>(instruments.size() * sizeof(SnapshotInstrument)));
    output.write(reinterpret_cast<const char*>(orders.data()),
                 static_cast<std::streamsize>(orders.size() * sizeof(SnapshotOrder)));
    output.flush();
    if (!output) return false;
    output.close();
    std::error_code error;
    if (retention_count == 0) return false;
    for (std::size_t index = retention_count; index > 1; --index) {
        const auto older = path + ".bak." + std::to_string(index - 1);
        const auto newer = path + ".bak." + std::to_string(index);
        if (std::filesystem::exists(older, error)) {
            std::filesystem::rename(older, newer, error);
            error.clear();
        }
    }
    if (std::filesystem::exists(path, error)) {
        std::filesystem::copy_file(path, path + ".bak.1",
                                   std::filesystem::copy_options::overwrite_existing, error);
        if (error) return false;
    }
    error.clear();
    std::filesystem::rename(temporary, path, error);
    return !error;
}

bool BookSnapshotFile::restore(const std::string& path, LobEngine& engine,
                               uint64_t& journal_sequence) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const auto file_size = input.tellg();
    if (file_size < static_cast<std::streamoff>(sizeof(SnapshotHeader))) return false;
    input.seekg(0);

    SnapshotHeader header{};
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!input || std::memcmp(header.magic, "LOBSNAP1", 8) != 0 ||
        header.version != 2 || header.header_size != sizeof(SnapshotHeader)) return false;

    const uint64_t expected_payload =
        static_cast<uint64_t>(header.instrument_count) * sizeof(SnapshotInstrument) +
        static_cast<uint64_t>(header.order_count) * sizeof(SnapshotOrder);
    if (header.payload_bytes != expected_payload ||
        static_cast<uint64_t>(file_size) != sizeof(SnapshotHeader) + expected_payload) return false;

    std::vector<SnapshotInstrument> instruments(header.instrument_count);
    std::vector<SnapshotOrder> orders(header.order_count);
    input.read(reinterpret_cast<char*>(instruments.data()),
               static_cast<std::streamsize>(instruments.size() * sizeof(SnapshotInstrument)));
    input.read(reinterpret_cast<char*>(orders.data()),
               static_cast<std::streamsize>(orders.size() * sizeof(SnapshotOrder)));
    if (!input) return false;
    uint64_t checksum = fnv1a(reinterpret_cast<const uint8_t*>(instruments.data()),
                               instruments.size() * sizeof(SnapshotInstrument));
    checksum = fnv1a(reinterpret_cast<const uint8_t*>(orders.data()),
                     orders.size() * sizeof(SnapshotOrder), checksum);
    if (checksum != header.checksum || engine.instrument_count() != 0) return false;

    for (const auto& instrument : instruments) {
        if (!engine.restore_instrument({instrument.stock_id, instrument.ticker,
                                        instrument.trading_state, instrument.last_trade_price,
                                        instrument.cumulative_volume})) return false;
    }
    for (const auto& order : orders) {
        if (!engine.restore_order({order.order_id, order.price, order.shares,
                                   order.stock_id, order.side,
                                   order.participant})) return false;
    }
    if (!engine.check_consistency().valid()) return false;
    journal_sequence = header.journal_sequence;
    return true;
}

} // namespace core
