#pragma once

// Per-point display buffer layout (SPEC 7.4). Decoders write these types into
// plain memory or GpuAllocator memory; GPU backends read the same bytes.
//
// Positions: 3 x float32 per point, tightly packed, 12-byte stride
// (read as packed_float3 in MSL). Intensity: float32. Colour: 4 x uint8 RGBA.
// Label: uint32. One buffer per attribute; absent attributes are not allocated.

#include <cstdint>
#include <type_traits>

namespace pointloom {

struct PackedPosition {
  float x, y, z;
};
static_assert(sizeof(PackedPosition) == 12, "positions must have a 12-byte stride");
static_assert(alignof(PackedPosition) == 4);
static_assert(std::is_trivially_copyable_v<PackedPosition>);

struct Rgba8 {
  uint8_t r, g, b, a;
};
static_assert(sizeof(Rgba8) == 4, "colours are 4 x uint8 (R, G, B, A)");
static_assert(std::is_trivially_copyable_v<Rgba8>);

using LabelValue = uint32_t;
using IntensityValue = float;
static_assert(sizeof(LabelValue) == 4 && sizeof(IntensityValue) == 4);

}  // namespace pointloom
