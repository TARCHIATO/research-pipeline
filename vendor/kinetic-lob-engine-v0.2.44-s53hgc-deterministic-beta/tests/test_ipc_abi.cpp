#include "kinetic/ipc/IpcAbi.h"

#include <cassert>
#include <cstddef>
#include <cstdint>

int main() {
    using namespace kinetic::ipc;
    const auto layout = makeIpcRegionLayout(1024U, 64U);
    assert(layout.valid);
    assert(layout.data_offset % kIpcCacheLine == 0U);
    assert(layout.control_offset % kIpcCacheLine == 0U);
    assert(layout.data_offset < layout.control_offset);
    assert(layout.total_size > layout.control_offset);

    IpcAbiHeader header{};
    assert(initializeIpcHeader(header, 7U, 3U, 1024U, 64U));
    assert(validateIpcHeader(header, layout.total_size) == IpcAbiStatus::Valid);
    assert(header.data_record_bytes == 128U);
    assert(header.control_record_bytes == 64U);

    auto tampered = header;
    tampered.session_id = 8U;
    assert(validateIpcHeader(tampered, layout.total_size) ==
           IpcAbiStatus::BadChecksum);

    tampered = header;
    tampered.magic = 0U;
    assert(validateIpcHeader(tampered, layout.total_size) ==
           IpcAbiStatus::InvalidMagic);

    tampered = header;
    tampered.data_record_bytes = 64U;
    assert(validateIpcHeader(tampered, layout.total_size) ==
           IpcAbiStatus::InvalidRecordSize);

    assert(!makeIpcRegionLayout(3U, 64U).valid);
    assert(initializeIpcHeader(header, 7U, 3U, 1024U, 64U));
    assert(validateIpcHeader(header, layout.total_size - 1U) ==
           IpcAbiStatus::RegionTooSmall);
    return 0;
}
