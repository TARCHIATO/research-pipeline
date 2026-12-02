#pragma once

#include <cstddef>

namespace kinetic::ipc {

class SharedMemoryRegion final {
public:
    SharedMemoryRegion() = default;
    SharedMemoryRegion(const SharedMemoryRegion&) = delete;
    SharedMemoryRegion& operator=(const SharedMemoryRegion&) = delete;
    ~SharedMemoryRegion() noexcept;

    [[nodiscard]] bool create(const char* name, std::size_t size) noexcept;
    [[nodiscard]] bool open(const char* name, std::size_t size) noexcept;
    void close() noexcept;
    [[nodiscard]] void* address() const noexcept { return address_; }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool valid() const noexcept { return address_ != nullptr; }

private:
    int descriptor_{-1};
    void* address_{nullptr};
    std::size_t size_{0U};
};

}  // namespace kinetic::ipc
