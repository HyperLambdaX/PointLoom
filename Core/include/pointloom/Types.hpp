#pragma once

// Basic value types shared by the Facade and the core internals.
// This header is imported into Swift, so it must follow SPEC 7.1:
// plain structs and enums only, no templates.

#include <cstdint>

namespace pointloom {

/// Stable identifier of a file in the workspace. Starts at 1; 0 means "none".
using FileId = uint64_t;

/// A 3D vector in double precision (world coordinates are always double).
struct Vec3d {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

/// An opaque colour with 8-bit sRGB-encoded channels (SPEC 7.4).
struct Color8 {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
};

}  // namespace pointloom
