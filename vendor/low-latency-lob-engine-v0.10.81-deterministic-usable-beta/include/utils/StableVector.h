#ifndef STABLE_VECTOR_H
#define STABLE_VECTOR_H

#include <vector>
#include <memory>
#include <array>
#include <cstddef>

template <class T, std::size_t ChunkSize>
class StableVector {
    // Chunk size must be a power of two to enable branch-free index computation through bit shifts and bit masks
    static_assert((ChunkSize& (ChunkSize - 1)) == 0 && ChunkSize > 0,
        "ChunkSize must be a power of two.");

public:
    StableVector() = default;

    // Disable copying to avoid expensive deep copies while allowing ownership transfer
    StableVector(const StableVector&) = delete;
    StableVector& operator=(const StableVector&) = delete;
    StableVector(StableVector&&) noexcept = default;
    StableVector& operator=(StableVector&&) noexcept = default;

    // Constant-time random access while preserving stable references across growth
    T& operator[](std::size_t i) {
        std::size_t chunk_idx = i >> SHIFT_VAL;
        std::size_t offset = i & MASK_VAL;
        return (*m_chunks[chunk_idx])[offset];
    }

    const T& operator[](std::size_t i) const {
        std::size_t chunk_idx = i >> SHIFT_VAL;
        std::size_t offset = i & MASK_VAL;
        return (*m_chunks[chunk_idx])[offset];
    }

    // Grow the logical size without relocating previously allocated chunks
    // Existing object addresses remain valid after expansion
    void resize(std::size_t new_size) {
        std::size_t required_chunks = (new_size + ChunkSize - 1) >> SHIFT_VAL;

        // Reserve chunk pointers upfront to minimize pointer array reallocations
        m_chunks.reserve(required_chunks);

        while (m_chunks.size() < required_chunks) {
            m_chunks.push_back(std::make_unique<std::array<T, ChunkSize>>());
        }

        m_size = new_size;
    }

    // Allocate an additional chunk while preserving pointer stability
    void append_chunk() {
        m_chunks.push_back(std::make_unique<std::array<T, ChunkSize>>());
        m_size += ChunkSize;
    }

    std::size_t size() const { return m_size; }
    std::size_t capacity() const { return m_chunks.size() * ChunkSize; }

private:
    // Compile-time log2 used to replace divisions by bit shifts
    static constexpr std::size_t compile_log2(std::size_t val) {
        return (val <= 1) ? 0 : 1 + compile_log2(val >> 1);
    }

    static constexpr std::size_t SHIFT_VAL = compile_log2(ChunkSize);
    static constexpr std::size_t MASK_VAL = ChunkSize - 1;

    // Chunked contiguous storage providing stable element addresses while avoiding full-buffer reallocations as the container grows
    std::vector<std::unique_ptr<std::array<T, ChunkSize>>> m_chunks;

    // Logical number of elements currently exposed by the container
    std::size_t m_size = 0;
};

#endif