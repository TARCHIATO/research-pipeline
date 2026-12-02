#include "kinetic/snapshot/SnapshotBuffer.h"

#include <cstring>

namespace kinetic::snapshot {

std::uint32_t checksum(const SnapshotData& data) noexcept {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&data);
    constexpr std::size_t length = sizeof(SnapshotData);
    std::uint32_t hash = 2166136261U;
    for (std::size_t i = 0U; i < length; ++i) {
        hash ^= bytes[i];
        hash *= 16777619U;
    }
    return hash;
}

DoubleSnapshotBuffer::DoubleSnapshotBuffer() noexcept {
    slots_[0U].state.store(SlotState::Consumed, std::memory_order_relaxed);
    slots_[1U].state.store(SlotState::Consumed, std::memory_order_relaxed);
}

bool DoubleSnapshotBuffer::publish(const SnapshotData& data) noexcept {
    const std::size_t candidate = producer_slot_ ^ 1U;
    Slot& slot = slots_[candidate];
    if (slot.state.load(std::memory_order_acquire) != SlotState::Consumed) {
        return false;
    }

    slot.state.store(SlotState::Writing, std::memory_order_relaxed);
    slot.generation = next_generation_++;
    slot.envelope.data = data;
    slot.envelope.payload_bytes = static_cast<std::uint32_t>(sizeof(data));
    slot.envelope.digest = checksum(slot.envelope.data);
    slot.state.store(SlotState::Ready, std::memory_order_release);
    producer_slot_ = candidate;
    return true;
}

bool DoubleSnapshotBuffer::consume(SnapshotEnvelope& out) noexcept {
    const std::size_t candidate = consumer_slot_ ^ 1U;
    Slot& slot = slots_[candidate];
    if (slot.state.load(std::memory_order_acquire) != SlotState::Ready) {
        return false;
    }

    out = slot.envelope;
    const bool valid = out.payload_bytes == sizeof(SnapshotData) &&
                       out.digest == checksum(out.data);
    slot.state.store(SlotState::Consumed, std::memory_order_release);
    if (!valid) {
        return false;
    }
    consumer_slot_ = candidate;
    return true;
}

}  // namespace kinetic::snapshot
