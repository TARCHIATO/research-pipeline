#ifndef CORE_BOOK_SNAPSHOT_H
#define CORE_BOOK_SNAPSHOT_H

#include <cstdint>
#include <string>
#include "core/LobEngine.h"

namespace core {

// Versioned, self-contained state image. Snapshot creation is an off-hot-path
// operation and is expected to run while the single book owner is quiesced.
// The journal sequence in the header is the exact cut-over point for replay.
class BookSnapshotFile {
public:
    static bool write(const std::string& path, const LobEngine& engine,
                      uint64_t journal_sequence, std::size_t retention_count = 2);

    static bool restore(const std::string& path, LobEngine& engine,
                        uint64_t& journal_sequence);
};

} // namespace core

#endif
