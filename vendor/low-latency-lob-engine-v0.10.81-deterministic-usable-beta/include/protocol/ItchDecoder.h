#pragma once

#include "adapters/legacy/LegacySyntheticItchAdapter.h"

// Source-compatibility name for downstream prototype code. New code must use
// the explicit legacy adapter name; Phase 2 introduces the real Nasdaq type.
using ItchDecoder = lob::adapters::legacy::LegacySyntheticItchAdapter;
