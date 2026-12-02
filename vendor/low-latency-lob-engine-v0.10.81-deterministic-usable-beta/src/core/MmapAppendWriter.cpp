#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "core/MmapAppendWriter.h"

#include <algorithm>
#include <cstring>

#ifndef _WIN32
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace core {

MmapAppendWriter::MmapAppendWriter(const std::string& filepath, std::size_t initial_capacity_bytes) {
#ifndef _WIN32
    fd_ = ::open(filepath.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd_ == -1) return;

    struct stat existing{};
    if (::fstat(fd_, &existing) != 0) {
        ::close(fd_);
        fd_ = -1;
        return;
    }

    const std::size_t existing_size = static_cast<std::size_t>(existing.st_size);
    if (existing_size >= sizeof(PublicationFileHeader)) {
        PublicationFileHeader existing_header{};
        if (::pread(fd_, &existing_header, sizeof(existing_header), 0) !=
                static_cast<ssize_t>(sizeof(existing_header)) ||
            std::memcmp(existing_header.magic, "LOBEVT1", 8) != 0 ||
            existing_header.struct_size != sizeof(BookEvent) ||
            (existing_size - sizeof(PublicationFileHeader)) % sizeof(BookEvent) != 0) {
            ::close(fd_);
            fd_ = -1;
            return;
        }
        const std::size_t capacity = std::max(initial_capacity_bytes, existing_size);
        if (!grow(capacity)) {
            ::close(fd_);
            fd_ = -1;
            return;
        }
        write_offset_.store(existing_size, std::memory_order_relaxed);
        events_written_.store((existing_size - sizeof(PublicationFileHeader)) / sizeof(BookEvent),
                              std::memory_order_relaxed);
        return;
    }

    if (!grow(initial_capacity_bytes)) {
        ::close(fd_);
        fd_ = -1;
        return;
    }

    PublicationFileHeader header{};
    std::memcpy(header.magic, "LOBEVT1", 8); // Fixed-format file identifier
    header.struct_size = static_cast<uint32_t>(sizeof(BookEvent));
    header.reserved = 0;

    std::memcpy(mapped_, &header, sizeof(header));
    write_offset_.store(sizeof(header), std::memory_order_relaxed);
#else
    (void)filepath;
    (void)initial_capacity_bytes;
#endif
}

MmapAppendWriter::~MmapAppendWriter() {
    unmap();
#ifndef _WIN32
    if (fd_ != -1) {
        // Shrink the backing file to the number of bytes actually written.
        if (ftruncate(fd_, static_cast<off_t>(write_offset_.load(std::memory_order_relaxed))) != 0) {
            // Best-effort cleanup; oversized preallocation is harmless.
        }
        ::close(fd_);
    }
#endif
}

void MmapAppendWriter::unmap() {
#ifndef _WIN32
    if (mapped_) {
        munmap(mapped_, capacity_bytes_);
        mapped_ = nullptr;
    }
#endif
}

bool MmapAppendWriter::grow(std::size_t new_capacity_bytes) {
#ifndef _WIN32
    if (fd_ == -1) return false;

    if (ftruncate(fd_, static_cast<off_t>(new_capacity_bytes)) != 0) {
        return false;
    }

    unsigned char* new_map;
    if (mapped_) {
        // Prefer in-place remapping when supported to avoid copying.
#ifdef __linux__
        void* remapped = mremap(mapped_, capacity_bytes_, new_capacity_bytes, MREMAP_MAYMOVE);
        if (remapped == MAP_FAILED) return false;
        new_map = static_cast<unsigned char*>(remapped);
#else
        munmap(mapped_, capacity_bytes_);
        void* remapped = mmap(nullptr, new_capacity_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (remapped == MAP_FAILED) return false;
        new_map = static_cast<unsigned char*>(remapped);
#endif
    } else {
        void* mapped = mmap(nullptr, new_capacity_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (mapped == MAP_FAILED) return false;
        new_map = static_cast<unsigned char*>(mapped);
    }

    mapped_ = new_map;
    capacity_bytes_ = new_capacity_bytes;
    return true;
#else
    (void)new_capacity_bytes;
    return false;
#endif
}

bool MmapAppendWriter::append_batch(const BookEvent* events, std::size_t count) {
    if (!mapped_ || count == 0) [[unlikely]] return false;

    std::size_t current_offset = write_offset_.load(std::memory_order_relaxed);
    std::size_t needed = count * sizeof(BookEvent);

    if (current_offset + needed > capacity_bytes_) [[unlikely]] {
        // Grow geometrically to amortize remapping overhead.
        std::size_t new_capacity = capacity_bytes_ * 2;
        while (new_capacity < current_offset + needed) {
            new_capacity *= 2;
        }
        if (!grow(new_capacity)) return false;
    }

    std::memcpy(mapped_ + current_offset, events, needed);
    write_offset_.store(current_offset + needed, std::memory_order_relaxed);
    events_written_.fetch_add(count, std::memory_order_relaxed);
    return true;
}

}
