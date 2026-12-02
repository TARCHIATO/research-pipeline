#include "core/MmapEventReader.h"

#include <cstring>
#include "io/MappedFile.h"
#include "core/MmapAppendWriter.h"

namespace core {

bool MmapEventReader::for_each(const std::string& path,
                               const std::function<bool(const BookEvent&)>& function,
                               uint64_t first_sequence, JournalReplayStats* stats) {
    MappedFile mapped(path);
    if (!mapped.open() || mapped.size() < sizeof(PublicationFileHeader)) return false;

    PublicationFileHeader header{};
    std::memcpy(&header, mapped.data(), sizeof(header));
    if (std::memcmp(header.magic, "LOBEVT1", 8) != 0 ||
        header.struct_size != sizeof(BookEvent)) return false;
    const std::size_t payload = mapped.size() - sizeof(header);
    if (payload % sizeof(BookEvent) != 0) return false;

    uint64_t expected = first_sequence;
    bool have_event = false;
    const auto* bytes = static_cast<const uint8_t*>(mapped.data()) + sizeof(header);
    const std::size_t count = payload / sizeof(BookEvent);
    for (std::size_t index = 0; index < count; ++index) {
        BookEvent event{};
        std::memcpy(&event, bytes + index * sizeof(BookEvent), sizeof(event));
        if (event.seq_no < first_sequence) continue;
        if (event.seq_no != expected) return false;
        if (!have_event) {
            if (stats) stats->first_sequence = event.seq_no;
            have_event = true;
        }
        if (stats) {
            ++stats->events_read;
            stats->last_sequence = event.seq_no;
        }
        if (!function(event)) return false;
        ++expected;
    }
    return true;
}

bool JournalReplayer::replay(const std::string& path, LobEngine& engine,
                             uint64_t first_sequence, JournalReplayStats* stats) {
    return MmapEventReader::for_each(path,
        [&](const BookEvent& event) {
            switch (event.type) {
            case BookEventType::ADD:
                engine.on_add_order(event.order_id, event.side,
                                    static_cast<uint32_t>(event.shares), event.stock,
                                    event.price, event.exchange_timestamp);
                break;
            case BookEventType::EXECUTE:
                engine.on_order_executed(event.order_id, static_cast<uint32_t>(event.shares),
                                         event.exchange_timestamp);
                break;
            case BookEventType::CANCEL:
                engine.on_order_cancel(event.order_id, static_cast<uint32_t>(event.shares),
                                       event.exchange_timestamp);
                break;
            case BookEventType::DELETE:
                engine.on_order_delete(event.order_id, event.exchange_timestamp);
                break;
            case BookEventType::REPLACE:
                engine.on_order_replace(event.order_id, event.order_id2,
                                        static_cast<uint32_t>(event.shares), event.price,
                                        event.exchange_timestamp);
                break;
            case BookEventType::TRADE:
                engine.on_trade(event.stock, event.order_id, event.side,
                                static_cast<uint32_t>(event.shares), event.price,
                                event.order_id2, event.exchange_timestamp);
                break;
            case BookEventType::CROSS_TRADE:
                engine.on_cross_trade(event.stock, event.shares, event.price,
                                      event.order_id2, event.side, event.exchange_timestamp);
                break;
            case BookEventType::TRADING_STATE:
                engine.on_trading_state_change(event.stock, event.trading_state,
                                               event.exchange_timestamp);
                break;
            }
            if (stats) ++stats->events_applied;
            return true;
        }, first_sequence, stats);
}

bool journal_last_sequence(const std::string& path, uint64_t& sequence,
                           bool& has_event) {
    sequence = 0;
    has_event = false;
    MappedFile mapped(path);
    if (!mapped.open() || mapped.size() < sizeof(PublicationFileHeader)) return false;
    PublicationFileHeader header{};
    std::memcpy(&header, mapped.data(), sizeof(header));
    if (std::memcmp(header.magic, "LOBEVT1", 8) != 0 ||
        header.struct_size != sizeof(BookEvent)) return false;
    const std::size_t payload = mapped.size() - sizeof(header);
    if (payload % sizeof(BookEvent) != 0) return false;
    const std::size_t count = payload / sizeof(BookEvent);
    if (count == 0) return true;
    const auto* bytes = static_cast<const uint8_t*>(mapped.data()) + sizeof(header);
    BookEvent first{};
    std::memcpy(&first, bytes, sizeof(first));
    uint64_t expected = first.seq_no;
    for (std::size_t index = 0; index < count; ++index) {
        BookEvent event{};
        std::memcpy(&event, bytes + index * sizeof(BookEvent), sizeof(event));
        if (event.seq_no != expected) return false;
        sequence = event.seq_no;
        ++expected;
    }
    has_event = true;
    return true;
}

} // namespace core
