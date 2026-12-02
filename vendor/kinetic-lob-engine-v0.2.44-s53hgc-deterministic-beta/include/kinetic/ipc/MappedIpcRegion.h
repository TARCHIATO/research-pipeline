#pragma once

#include "kinetic/ipc/IpcAbi.h"
#include "kinetic/ipc/SpscRingAliases.h"

#include <cstddef>
#include <cstdint>
#include <new>

namespace kinetic::ipc {

template <std::size_t DataCapacity, std::size_t ControlCapacity>
class MappedIpcRegion final {
public:
    using DataQueue = DataRing<DataCapacity>;
    using ControlQueue = ControlRing<ControlCapacity>;

    MappedIpcRegion() = default;
    MappedIpcRegion(const MappedIpcRegion&) = delete;
    MappedIpcRegion& operator=(const MappedIpcRegion&) = delete;

    [[nodiscard]] static std::size_t requiredBytes() noexcept {
        const IpcRegionLayout layout =
            makeIpcRegionLayout(DataCapacity, ControlCapacity);
        return layout.valid ? layout.total_size : 0U;
    }

    // Producer-side construction. The caller owns the backing mapping and
    // must keep it alive until destroy() has completed after quiescence.
    [[nodiscard]] bool initialize(void* address, const std::size_t bytes,
                                  const std::uint64_t session_id,
                                  const std::uint64_t generation) noexcept {
        const IpcRegionLayout layout =
            makeIpcRegionLayout(DataCapacity, ControlCapacity);
        if (address == nullptr || !layout.valid || bytes < layout.total_size ||
            reinterpret_cast<std::uintptr_t>(address) % alignof(IpcAbiHeader) != 0U) {
            return false;
        }
        header_ = ::new (address) IpcAbiHeader{};
        if (!initializeIpcHeader(*header_, session_id, generation, DataCapacity,
                                 ControlCapacity)) {
            header_->~IpcAbiHeader();
            header_ = nullptr;
            return false;
        }
        data_ = ::new (static_cast<std::byte*>(address) + layout.data_offset)
            DataQueue{};
        control_ = ::new (static_cast<std::byte*>(address) + layout.control_offset)
            ControlQueue{};
        return true;
    }

    // Consumer-side attach. No constructors run here: all objects already
    // exist in the shared mapping and the header is validated first.
    [[nodiscard]] bool attach(void* address, const std::size_t bytes) noexcept {
        if (address == nullptr ||
            reinterpret_cast<std::uintptr_t>(address) % alignof(IpcAbiHeader) != 0U ||
            bytes < sizeof(IpcAbiHeader)) {
            return false;
        }
        auto* candidate = std::launder(reinterpret_cast<IpcAbiHeader*>(address));
        if (validateIpcHeader(*candidate, bytes) != IpcAbiStatus::Valid ||
            candidate->data_capacity != DataCapacity ||
            candidate->control_capacity != ControlCapacity) {
            return false;
        }
        header_ = candidate;
        data_ = std::launder(reinterpret_cast<DataQueue*>(
            static_cast<std::byte*>(address) + candidate->data_offset));
        control_ = std::launder(reinterpret_cast<ControlQueue*>(
            static_cast<std::byte*>(address) + candidate->control_offset));
        return true;
    }

    void destroy() noexcept {
        if (control_ != nullptr) {
            control_->~ControlQueue();
        }
        if (data_ != nullptr) {
            data_->~DataQueue();
        }
        if (header_ != nullptr) {
            header_->~IpcAbiHeader();
        }
        header_ = nullptr;
        data_ = nullptr;
        control_ = nullptr;
    }

    [[nodiscard]] IpcAbiHeader* header() noexcept { return header_; }
    [[nodiscard]] const IpcAbiHeader* header() const noexcept { return header_; }
    [[nodiscard]] DataQueue* data() noexcept { return data_; }
    [[nodiscard]] ControlQueue* control() noexcept { return control_; }
    [[nodiscard]] bool attached() const noexcept {
        return header_ != nullptr && data_ != nullptr && control_ != nullptr;
    }

private:
    IpcAbiHeader* header_{nullptr};
    DataQueue* data_{nullptr};
    ControlQueue* control_{nullptr};
};

}  // namespace kinetic::ipc
