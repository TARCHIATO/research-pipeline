#pragma once

#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/contract/ControlRecord.h"
#include "kinetic/ipc/SpscRing.h"

#include <cstddef>

namespace kinetic::ipc {

template <std::size_t Capacity>
using DataRing = BoundedSpscRing<contract::CanonicalRecord, Capacity>;

template <std::size_t Capacity>
using ControlRing = BoundedSpscRing<contract::ControlRecord, Capacity>;

}  // namespace kinetic::ipc
