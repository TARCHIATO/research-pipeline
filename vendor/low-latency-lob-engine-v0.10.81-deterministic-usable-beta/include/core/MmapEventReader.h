#ifndef CORE_MMAP_EVENT_READER_H
#define CORE_MMAP_EVENT_READER_H

#include <cstdint>
#include <functional>
#include <string>
#include "core/BookEvent.h"
#include "core/LobEngine.h"

namespace core {

struct JournalReplayStats {
    uint64_t events_read = 0;
    uint64_t events_applied = 0;
    uint64_t first_sequence = 0;
    uint64_t last_sequence = 0;
};

class MmapEventReader {
public:
    static bool for_each(const std::string& path,
                         const std::function<bool(const BookEvent&)>& function,
                         uint64_t first_sequence = 0,
                         JournalReplayStats* stats = nullptr);
};

class JournalReplayer {
public:
    static bool replay(const std::string& path, LobEngine& engine,
                       uint64_t first_sequence = 0,
                       JournalReplayStats* stats = nullptr);
};

// Returns the highest sequence in a verified journal. `has_event` is false
// for a valid empty journal and distinguishes it from a read/format error.
bool journal_last_sequence(const std::string& path, uint64_t& sequence,
                           bool& has_event);

} // namespace core

#endif
