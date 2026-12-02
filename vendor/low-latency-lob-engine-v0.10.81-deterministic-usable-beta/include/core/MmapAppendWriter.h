#ifndef CORE_MMAP_APPEND_WRITER_H
#define CORE_MMAP_APPEND_WRITER_H

#include <cstdint>
#include <cstddef>
#include <atomic>
#include <string>
#include "core/BookEvent.h"

// Fixed-format persistent event journal backed by a memory-mapped file.
// Provides deterministic replay storage without stream buffering overhead.
namespace core {

#pragma pack(push, 1)
struct PublicationFileHeader {
    char     magic[8];      // File format identifier
    uint32_t struct_size;   // Serialized BookEvent size
    uint32_t reserved;
};
#pragma pack(pop)

static_assert(sizeof(PublicationFileHeader) == 16, "File header must be exactly 16 bytes");

class MmapAppendWriter {
public:
    explicit MmapAppendWriter(const std::string& filepath,
                               std::size_t initial_capacity_bytes = std::size_t{1} << 30);
    ~MmapAppendWriter();

    MmapAppendWriter(const MmapAppendWriter&) = delete;
    MmapAppendWriter& operator=(const MmapAppendWriter&) = delete;

    bool is_open() const { return mapped_ != nullptr; }

    // Append events sequentially, expanding storage only when capacity is exhausted.
    bool append_batch(const BookEvent* events, std::size_t count);

    std::uint64_t events_written() const { return events_written_.load(std::memory_order_relaxed); }
    std::uint64_t bytes_written() const { return write_offset_.load(std::memory_order_relaxed); }

private:
    bool grow(std::size_t new_capacity_bytes);
    void unmap();

    int            fd_ = -1;
    unsigned char* mapped_ = nullptr;
    std::size_t    capacity_bytes_ = 0; // Owned by the writer thread

    // Single-writer counters exposed to monitoring paths.
    std::atomic<std::size_t>   write_offset_{0};
    std::atomic<std::uint64_t> events_written_{0};
};

} // namespace core

#endif