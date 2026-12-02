#include "core/CompleteSnapshot.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/PortableBinary.h"
#include "core/SnapshotRecordCodec.h"
#include "utils/Sha256.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace core {
namespace {

using lob::domain::NormalizedEvent;
using portable::BinaryReader;
using portable::BinaryWriter;
using snapshot::MatchRecord;
using snapshot::SnapshotRecordCodec;
using snapshot::StockDirectoryRecord;
using snapshot::StructuralRecord;

constexpr std::array<std::uint8_t, 8> magic{
    'L', 'O', 'B', 'S', 'N', 'P', '3', 0};
constexpr std::uint8_t source_present_flag = 1;

struct Header final {
    std::uint64_t journal_sequence = 0;
    std::uint64_t record_count = 0;
    std::uint64_t payload_bytes = 0;
    lob::domain::StateValidity validity = lob::domain::StateValidity::Initializing;
    StateDigest state_digest{};
    std::optional<lob::domain::SourceIdentity> source;
    lob::utils::Sha256::Digest artifact_digest{};
};

lob::utils::Sha256::Digest artifact_digest(
    std::span<const std::uint8_t> prefix,
    std::span<const std::uint8_t> payload) noexcept {
    lob::utils::Sha256 hash;
    hash.update(prefix.data(), prefix.size());
    hash.update(payload.data(), payload.size());
    return hash.finish();
}

bool inject_failure(IPersistenceBoundaryObserver* observer,
                    PersistenceOperation operation) noexcept {
    return observer != nullptr && observer->fail(operation);
}

bool write_synced(const std::string& path,
                  std::span<const std::uint8_t> bytes,
                  IPersistenceBoundaryObserver* observer) {
#ifndef _WIN32
    const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (descriptor < 0) return false;
    if (inject_failure(observer,
                       PersistenceOperation::SnapshotTemporaryWrite)) {
        ::close(descriptor);
        return false;
    }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto written = ::write(descriptor, bytes.data() + offset,
                                     bytes.size() - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            ::close(descriptor);
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotTemporaryWritten);
    const bool synced =
        !inject_failure(observer,
                        PersistenceOperation::SnapshotTemporarySync) &&
        ::fsync(descriptor) == 0;
    if (!synced) {
        ::close(descriptor);
        return false;
    }
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotTemporarySynced);
    const bool close_failed = inject_failure(
        observer, PersistenceOperation::SnapshotTemporaryClose);
    if (::close(descriptor) != 0 || close_failed) return false;
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotTemporaryClosed);
    return true;
#else
    (void)observer;
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    output.flush();
    return static_cast<bool>(output);
#endif
}

bool publish_atomically(const std::string& path,
                        std::span<const std::uint8_t> bytes,
                        std::size_t retention_count,
                        IPersistenceBoundaryObserver* observer) {
    if (retention_count == 0) return false;
    const std::string temporary = path + ".tmp";
    if (!write_synced(temporary, bytes, observer)) return false;

    std::error_code error;
    for (std::size_t index = retention_count; index > 1; --index) {
        const auto older = path + ".bak." + std::to_string(index - 1);
        const auto newer = path + ".bak." + std::to_string(index);
        if (std::filesystem::exists(older, error)) {
            if (inject_failure(
                    observer,
                    PersistenceOperation::SnapshotBackupRotationRename))
                return false;
            std::filesystem::rename(older, newer, error);
            if (error) return false;
        }
        error.clear();
    }
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotBackupsRotated);
    if (std::filesystem::exists(path, error)) {
        if (inject_failure(observer,
                           PersistenceOperation::SnapshotPreviousCopy))
            return false;
        std::filesystem::copy_file(path, path + ".bak.1",
            std::filesystem::copy_options::overwrite_existing, error);
        if (error) return false;
        if (observer != nullptr)
            observer->reached(PersistenceBoundary::SnapshotPreviousCopied);
#ifndef _WIN32
        const int backup =
            ::open((path + ".bak.1").c_str(), O_RDWR | O_CLOEXEC);
        if (backup < 0) return false;
        const bool backup_synced =
            !inject_failure(observer,
                            PersistenceOperation::SnapshotBackupSync) &&
            ::fsync(backup) == 0;
        const bool backup_close_failed = inject_failure(
            observer, PersistenceOperation::SnapshotBackupClose);
        const bool backup_closed = ::close(backup) == 0;
        if (backup_close_failed) return false;
        if (!backup_synced || !backup_closed) return false;
        if (observer != nullptr)
            observer->reached(PersistenceBoundary::SnapshotBackupSynced);
#endif
    }
    if (inject_failure(observer,
                       PersistenceOperation::SnapshotPublishRename))
        return false;
    std::filesystem::rename(temporary, path, error);
    if (error) return false;
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotPublished);
#ifndef _WIN32
    const auto parent = std::filesystem::path(path).parent_path();
    const std::string directory = parent.empty() ? "." : parent.string();
    const int descriptor = ::open(directory.c_str(), O_RDONLY);
    if (descriptor < 0) return false;
    const bool synced =
        !inject_failure(observer,
                        PersistenceOperation::SnapshotDirectorySync) &&
        ::fsync(descriptor) == 0;
    const bool directory_close_failed = inject_failure(
        observer, PersistenceOperation::SnapshotDirectoryClose);
    const bool closed = ::close(descriptor) == 0;
    if (directory_close_failed) return false;
    if (!synced || !closed) return false;
    if (observer != nullptr)
        observer->reached(PersistenceBoundary::SnapshotDirectorySynced);
    return true;
#else
    return true;
#endif
}

bool append_record(std::vector<std::uint8_t>& payload, std::uint64_t& count,
                   const StructuralRecord& record) {
    const auto encoded = SnapshotRecordCodec::encode(record);
    if (!encoded || payload.size() >
            std::numeric_limits<std::size_t>::max() - encoded->size()) return false;
    payload.insert(payload.end(), encoded->begin(), encoded->end());
    ++count;
    return true;
}

template <typename Stamped>
bool append_event(std::vector<std::uint8_t>& payload, std::uint64_t& count,
                  std::optional<lob::domain::SourceIdentity>& source,
                  const Stamped& stamped) {
    if (source && *source != stamped.context.source) return false;
    if (!source) source = stamped.context.source;
    return append_record(payload, count,
        StructuralRecord{NormalizedEvent{stamped.context, stamped.value}});
}

BinaryWriter header_prefix(const Header& header) {
    BinaryWriter writer(CompleteSnapshotFile::header_prefix_size);
    writer.raw(magic);
    writer.u32(CompleteSnapshotFile::format_version);
    writer.u32(CompleteSnapshotFile::header_size);
    writer.u64(header.journal_sequence);
    writer.u64(header.record_count);
    writer.u64(header.payload_bytes);
    writer.u32(StateDigest::schema_version);
    writer.u8(static_cast<std::uint8_t>(header.validity));
    writer.u8(header.source ? source_present_flag : 0);
    writer.u16(0);
    writer.raw(header.state_digest.bytes);
    writer.source_identity(header.source.value_or(lob::domain::SourceIdentity{}));
    return writer;
}

std::optional<Header> decode_header(std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < CompleteSnapshotFile::header_size) return std::nullopt;
    BinaryReader reader{bytes.first(CompleteSnapshotFile::header_size)};
    std::array<std::uint8_t, 8> decoded_magic{};
    std::uint32_t version = 0, size = 0, schema = 0;
    std::uint8_t validity = 0, flags = 0;
    std::uint16_t reserved = 0;
    Header header;
    lob::domain::SourceIdentity source{};
    if (!reader.raw(decoded_magic) || !reader.u32(version) || !reader.u32(size) ||
        !reader.u64(header.journal_sequence) || !reader.u64(header.record_count) ||
        !reader.u64(header.payload_bytes) || !reader.u32(schema) ||
        !reader.u8(validity) || !reader.u8(flags) || !reader.u16(reserved) ||
        !reader.raw(header.state_digest.bytes) || !reader.source_identity(source) ||
        !reader.raw(header.artifact_digest) || !reader.finish()) return std::nullopt;
    if (decoded_magic != magic || version != CompleteSnapshotFile::format_version ||
        size != CompleteSnapshotFile::header_size ||
        schema != StateDigest::schema_version || reserved != 0 ||
        (flags & ~source_present_flag) != 0 ||
        (validity != static_cast<std::uint8_t>(lob::domain::StateValidity::Valid) &&
         validity != static_cast<std::uint8_t>(lob::domain::StateValidity::Closed))) {
        return std::nullopt;
    }
    header.validity = static_cast<lob::domain::StateValidity>(validity);
    if ((flags & source_present_flag) != 0) header.source = source;
    return header;
}

}  // namespace

bool CompleteSnapshotFile::write(const std::string& path, const LobEngine& engine,
                                 const protocol::StockDirectory& directory,
                                 std::uint64_t journal_sequence,
                                 std::size_t retention_count,
                                 IPersistenceBoundaryObserver* boundary_observer,
                                 CompleteSnapshotIdentity* published_identity) {
    const auto digest = engine.state_digest();
    if (!digest || (engine.validity() != lob::domain::StateValidity::Valid &&
                    engine.validity() != lob::domain::StateValidity::Closed)) return false;

    std::vector<LobEngine::SnapshotInstrument> instruments;
    std::vector<LobEngine::SnapshotOrder> orders;
    engine.for_each_snapshot_record(
        [&](const auto& value) { instruments.push_back(value); },
        [&](const auto& value) { orders.push_back(value); });
    std::vector<StockDirectoryRecord> directories;
    directory.for_each_known([&](std::uint32_t locate, const auto& info) {
        directories.push_back({locate, info});
    });
    std::sort(directories.begin(), directories.end(), [](const auto& left,
                                                          const auto& right) {
        return left.instrument.internal_instrument_id <
               right.instrument.internal_instrument_id;
    });
    if (directories.size() != instruments.size()) return false;
    for (std::size_t index = 0; index < instruments.size(); ++index) {
        const auto& instrument = instruments[index];
        const auto& info = directories[index].instrument;
        std::uint64_t ticker = 0;
        std::memcpy(&ticker, info.ticker, sizeof(ticker));
        if (instrument.stock_id != index || info.internal_instrument_id != index ||
            instrument.ticker != ticker ||
            instrument.round_lot_size != info.round_lot_size ||
            instrument.trading_state != info.trading_state) return false;
    }

    std::vector<std::uint8_t> payload;
    std::uint64_t count = 0;
    for (const auto& value : instruments)
        if (!append_record(payload, count, StructuralRecord{value})) return false;
    for (const auto& value : orders)
        if (!append_record(payload, count, StructuralRecord{value})) return false;
    for (const auto& value : directories)
        if (!append_record(payload, count, StructuralRecord{value})) return false;

    std::optional<lob::domain::SourceIdentity> source;
    bool valid = true;
    const auto add = [&](const auto& optional) {
        if (valid && optional)
            valid = append_event(payload, count, source, *optional);
    };
    for (std::uint16_t id = 0; valid && id < engine.instrument_count(); ++id) {
        const auto* state = engine.auxiliary_state(id);
        if (!state) continue;
        add(state->directory); add(state->trading_status);
        for (const auto& value : state->regulatory_status) add(value);
        add(state->imbalance);
        for (const auto& value : state->reference_prices) add(value);
        add(state->ipo_quoting); add(state->auction_collar);
        for (const auto& value : state->operational_halts) add(value);
        add(state->direct_listing);
    }
    const auto& market = engine.market_auxiliary_state();
    add(market.circuit_breaker_thresholds);
    for (const auto& value : market.regulatory_status) add(value);

    using Position = std::pair<LobEngine::ParticipantPositionKey,
                               LobEngine::ParticipantPositionState>;
    std::vector<Position> positions;
    engine.for_each_participant_position([&](const auto& key, const auto& state) {
        positions.emplace_back(key, state);
    });
    std::sort(positions.begin(), positions.end(), [](const auto& left,
                                                      const auto& right) {
        if (left.first.stock_id != right.first.stock_id)
            return left.first.stock_id < right.first.stock_id;
        return left.first.participant < right.first.participant;
    });
    for (const auto& [key, state] : positions) {
        (void)key;
        valid = valid && append_event(payload, count, source, state);
    }

    std::vector<MatchRecord> matches;
    engine.for_each_match([&](std::uint64_t id, const auto& state) {
        matches.push_back({id, state});
    });
    std::sort(matches.begin(), matches.end(), [](const auto& left, const auto& right) {
        return left.match_id < right.match_id;
    });
    for (const auto& value : matches)
        valid = valid && append_record(payload, count, StructuralRecord{value});
    if (!valid) return false;

    Header header{journal_sequence, count, payload.size(), engine.validity(),
                  *digest, source, {}};
    BinaryWriter prefix = header_prefix(header);
    if (prefix.bytes().size() != header_prefix_size) return false;
    header.artifact_digest = artifact_digest(prefix.bytes(), payload);
    BinaryWriter file(header_size + payload.size());
    file.raw(prefix.bytes());
    file.raw(header.artifact_digest);
    file.raw(payload);
    if (!publish_atomically(path, file.bytes(), retention_count,
                            boundary_observer)) {
        return false;
    }
    if (published_identity != nullptr) {
        *published_identity = CompleteSnapshotIdentity{
            journal_sequence, *digest, source, header.artifact_digest};
    }
    return true;
}

std::optional<RestoredCompleteSnapshot> CompleteSnapshotFile::restore(
    const std::string& path, const CompleteSnapshotLimits& limits) {
    if (limits.active_order_capacity == 0) return std::nullopt;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const auto end = input.tellg();
    if (end < 0 || static_cast<std::uint64_t>(end) > limits.maximum_file_bytes ||
        static_cast<std::uint64_t>(end) < header_size) return std::nullopt;
    std::vector<std::uint8_t> file(static_cast<std::size_t>(end));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(file.data()),
               static_cast<std::streamsize>(file.size()));
    if (!input) return std::nullopt;

    const auto header = decode_header(file);
    if (!header || header->payload_bytes != file.size() - header_size) return std::nullopt;
    const std::span<const std::uint8_t> payload{file.data() + header_size,
                                                file.size() - header_size};
    if (artifact_digest(std::span<const std::uint8_t>{file.data(), header_prefix_size},
                        payload) != header->artifact_digest) return std::nullopt;

    std::vector<LobEngine::SnapshotInstrument> instruments;
    std::vector<LobEngine::SnapshotOrder> orders;
    std::vector<StockDirectoryRecord> directories;
    std::vector<MatchRecord> matches;
    std::vector<NormalizedEvent> events;
    std::size_t offset = 0;
    for (std::uint64_t index = 0; index < header->record_count; ++index) {
        const auto decoded = SnapshotRecordCodec::decode_one(payload.subspan(offset));
        if (!decoded || decoded.consumed == 0) return std::nullopt;
        std::visit([&](const auto& value) {
            using Value = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Value, LobEngine::SnapshotInstrument>)
                instruments.push_back(value);
            else if constexpr (std::is_same_v<Value, LobEngine::SnapshotOrder>)
                orders.push_back(value);
            else if constexpr (std::is_same_v<Value, StockDirectoryRecord>)
                directories.push_back(value);
            else if constexpr (std::is_same_v<Value, MatchRecord>)
                matches.push_back(value);
            else
                events.push_back(value);
        }, *decoded.record);
        offset += decoded.consumed;
    }
    if (offset != payload.size() || instruments.size() > LobEngine::MAX_TICKERS ||
        orders.size() > limits.active_order_capacity) return std::nullopt;
    for (const auto& event : events) {
        if (!header->source || event.context.source != *header->source) return std::nullopt;
    }

    std::sort(instruments.begin(), instruments.end(), [](const auto& left, const auto& right) {
        return left.stock_id < right.stock_id;
    });
    std::sort(directories.begin(), directories.end(), [](const auto& left,
                                                          const auto& right) {
        return left.instrument.internal_instrument_id <
               right.instrument.internal_instrument_id;
    });
    if (directories.size() != instruments.size()) return std::nullopt;
    std::array<bool, LobEngine::MAX_TICKERS> known{};
    for (std::size_t index = 0; index < instruments.size(); ++index) {
        const auto& instrument = instruments[index];
        const auto& info = directories[index].instrument;
        std::uint64_t ticker = 0;
        std::memcpy(&ticker, info.ticker, sizeof(ticker));
        if (instrument.stock_id != index || info.internal_instrument_id != index ||
            instrument.ticker != ticker ||
            instrument.round_lot_size != info.round_lot_size ||
            instrument.trading_state != info.trading_state) return std::nullopt;
        known[instrument.stock_id] = true;
    }

    std::vector<LobEngine::InstrumentAuxiliaryState> auxiliary(LobEngine::MAX_TICKERS);
    LobEngine::MarketAuxiliaryState market;
    std::vector<LobEngine::ParticipantPositionState> positions;
    bool routed = true;
    const auto set_once = [&](auto& destination, const auto& stamped) {
        if (destination) routed = false;
        else destination = stamped;
    };
    for (const auto& event : events) {
        std::visit([&](const auto& value) {
            using Value = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Value, lob::domain::MarketParticipantPositionEvent>) {
                const auto id = value.instrument_id.value();
                if (id >= LobEngine::MAX_TICKERS || !known[id]) routed = false;
                else positions.push_back({event.context, value});
            } else if constexpr (std::is_same_v<Value, lob::domain::CircuitBreakerThresholdEvent>) {
                set_once(market.circuit_breaker_thresholds,
                         LobEngine::StampedState<Value>{event.context, value});
            } else if constexpr (std::is_same_v<Value, lob::domain::RegulatoryStatusEvent>) {
                const auto kind = static_cast<std::size_t>(value.kind);
                if (value.instrument_id) {
                    const auto id = value.instrument_id->value();
                    if (id >= LobEngine::MAX_TICKERS || !known[id]) {
                        routed = false; return;
                    }
                    set_once(auxiliary[id].regulatory_status[kind],
                             LobEngine::StampedState<Value>{event.context, value});
                } else {
                    set_once(market.regulatory_status[kind],
                             LobEngine::StampedState<Value>{event.context, value});
                }
            } else if constexpr (
                std::is_same_v<Value, lob::domain::InstrumentDirectoryEvent> ||
                std::is_same_v<Value, lob::domain::TradingStatusEvent> ||
                std::is_same_v<Value, lob::domain::ImbalanceEvent> ||
                std::is_same_v<Value, lob::domain::ReferencePriceEvent> ||
                std::is_same_v<Value, lob::domain::IpoQuotingPeriodEvent> ||
                std::is_same_v<Value, lob::domain::AuctionCollarEvent> ||
                std::is_same_v<Value, lob::domain::OperationalHaltEvent> ||
                std::is_same_v<Value,
                    lob::domain::DirectListingPriceDiscoveryEvent>) {
                const auto id = value.instrument_id.value();
                if (id >= LobEngine::MAX_TICKERS || !known[id]) {
                    routed = false; return;
                }
                auto stamped = LobEngine::StampedState<Value>{event.context, value};
                if constexpr (std::is_same_v<Value, lob::domain::InstrumentDirectoryEvent>)
                    set_once(auxiliary[id].directory, stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::TradingStatusEvent>)
                    set_once(auxiliary[id].trading_status, stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::ImbalanceEvent>)
                    set_once(auxiliary[id].imbalance, stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::ReferencePriceEvent>)
                    set_once(auxiliary[id].reference_prices[static_cast<std::size_t>(value.kind)], stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::IpoQuotingPeriodEvent>)
                    set_once(auxiliary[id].ipo_quoting, stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::AuctionCollarEvent>)
                    set_once(auxiliary[id].auction_collar, stamped);
                else if constexpr (std::is_same_v<Value, lob::domain::OperationalHaltEvent>) {
                    const auto market_index = value.market_code.view() == "Q" ? 0 :
                                              value.market_code.view() == "B" ? 1 : 2;
                    set_once(auxiliary[id].operational_halts[market_index], stamped);
                } else if constexpr (std::is_same_v<Value, lob::domain::DirectListingPriceDiscoveryEvent>)
                    set_once(auxiliary[id].direct_listing, stamped);
            } else {
                routed = false;
            }
        }, event.payload);
    }
    const std::size_t position_capacity = limits.participant_position_capacity == 0
        ? limits.active_order_capacity : limits.participant_position_capacity;
    const std::size_t match_capacity = limits.match_capacity == 0
        ? limits.active_order_capacity : limits.match_capacity;
    if (!routed || positions.size() > position_capacity || matches.size() > match_capacity)
        return std::nullopt;

    auto engine = std::make_unique<LobEngine>(
        limits.active_order_capacity, limits.active_order_capacity, nullptr,
        limits.participant_position_capacity, limits.match_capacity);
    auto directory = std::make_unique<protocol::StockDirectory>();
    for (const auto& value : instruments) if (!engine->restore_instrument(value)) return std::nullopt;
    for (const auto& value : orders) if (!engine->restore_order(value)) return std::nullopt;
    for (const auto& value : instruments) {
        if (!engine->restore_instrument_auxiliary(value.stock_id,
                                                   auxiliary[value.stock_id])) return std::nullopt;
    }
    if (!engine->restore_market_auxiliary(market)) return std::nullopt;
    for (const auto& state : positions) {
        LobEngine::ParticipantPositionKey key{};
        key.stock_id = static_cast<std::uint16_t>(state.value.instrument_id.value());
        std::memcpy(key.participant.data(), state.value.participant.view().data(),
                    state.value.participant.size());
        if (!engine->restore_participant_position(key, state)) return std::nullopt;
    }
    for (const auto& value : matches)
        if (!engine->restore_match(value.match_id, value.state)) return std::nullopt;
    if (!engine->restore_validity(header->validity) ||
        engine->state_digest() != header->state_digest) return std::nullopt;

    for (const auto& value : directories)
        if (!directory->restore_instrument(value.stock_locate, value.instrument))
            return std::nullopt;
    for (const auto& value : directories) {
        const auto symbol = engine->instrument_symbol(
            static_cast<std::uint16_t>(value.instrument.internal_instrument_id));
        if (!symbol || std::memcmp(symbol->data(), value.instrument.ticker, 8) != 0)
            return std::nullopt;
    }
    return RestoredCompleteSnapshot{std::move(engine), std::move(directory),
                                    header->journal_sequence, header->state_digest,
                                    header->source, header->artifact_digest};
}

std::optional<CompleteSnapshotIdentity> CompleteSnapshotFile::inspect_identity(
    const std::string& path, const CompleteSnapshotLimits& limits) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const auto end = input.tellg();
    if (end < 0 || static_cast<std::uint64_t>(end) > limits.maximum_file_bytes ||
        static_cast<std::uint64_t>(end) < header_size) return std::nullopt;

    std::array<std::uint8_t, header_size> encoded_header{};
    input.seekg(0);
    input.read(reinterpret_cast<char*>(encoded_header.data()),
               static_cast<std::streamsize>(encoded_header.size()));
    if (!input) return std::nullopt;
    const auto header = decode_header(encoded_header);
    if (!header || header->payload_bytes !=
                       static_cast<std::uint64_t>(end) - header_size) {
        return std::nullopt;
    }

    lob::utils::Sha256 hash;
    hash.update(encoded_header.data(), header_prefix_size);
    std::array<std::uint8_t, 64 * 1024> buffer{};
    std::uint64_t remaining = header->payload_bytes;
    while (remaining != 0) {
        const auto chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        input.read(reinterpret_cast<char*>(buffer.data()),
                   static_cast<std::streamsize>(chunk));
        if (!input) return std::nullopt;
        hash.update(buffer.data(), chunk);
        remaining -= chunk;
    }
    if (hash.finish() != header->artifact_digest) return std::nullopt;
    return CompleteSnapshotIdentity{
        header->journal_sequence, header->state_digest, header->source,
        header->artifact_digest};
}

}  // namespace core
