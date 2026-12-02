#include "kinetic/ipc/SharedMemoryRegion.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <limits>

namespace kinetic::ipc {

namespace {

bool validName(const char* name) noexcept {
    return name != nullptr && name[0] == '/' && name[1] != '\0';
}

bool representableAsOffT(const std::size_t size) noexcept {
    return size <= static_cast<std::size_t>(std::numeric_limits<off_t>::max());
}

}  // namespace

SharedMemoryRegion::~SharedMemoryRegion() noexcept { close(); }

bool SharedMemoryRegion::create(const char* name, const std::size_t size) noexcept {
    close();
    if (!validName(name) || size == 0U || !representableAsOffT(size)) {
        return false;
    }
    descriptor_ = ::shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (descriptor_ < 0 || ::ftruncate(descriptor_, static_cast<off_t>(size)) != 0) {
        close();
        ::shm_unlink(name);
        return false;
    }
    address_ = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED,
                      descriptor_, 0);
    if (address_ == MAP_FAILED) {
        address_ = nullptr;
        close();
        ::shm_unlink(name);
        return false;
    }
    size_ = size;
    return true;
}

bool SharedMemoryRegion::open(const char* name, const std::size_t size) noexcept {
    close();
    if (!validName(name) || size == 0U || !representableAsOffT(size)) {
        return false;
    }
    descriptor_ = ::shm_open(name, O_RDWR, 0600);
    if (descriptor_ < 0) {
        return false;
    }
    struct stat metadata {};
    if (::fstat(descriptor_, &metadata) != 0 ||
        metadata.st_size < static_cast<off_t>(size)) {
        close();
        return false;
    }
    address_ = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED,
                      descriptor_, 0);
    if (address_ == MAP_FAILED) {
        address_ = nullptr;
        close();
        return false;
    }
    size_ = size;
    return true;
}

void SharedMemoryRegion::close() noexcept {
    if (address_ != nullptr) {
        (void)::munmap(address_, size_);
    }
    if (descriptor_ >= 0) {
        (void)::close(descriptor_);
    }
    address_ = nullptr;
    descriptor_ = -1;
    size_ = 0U;
}

}  // namespace kinetic::ipc
