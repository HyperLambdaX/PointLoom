#pragma once

// PCD scalar types and unaligned loads. Binary values are always read with
// memcpy, never by casting byte pointers (SPEC 8.1).

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "pointloom/data/PointLayout.hpp"

namespace pointloom::io {

static_assert(std::endian::native == std::endian::little, "PCD binary data is little-endian");

enum class ScalarType : uint8_t { Int8, UInt8, Int16, UInt16, Int32, UInt32, Int64, UInt64, Float32, Float64 };

constexpr uint32_t scalarSize(ScalarType t) noexcept {
  switch (t) {
    case ScalarType::Int8:
    case ScalarType::UInt8: return 1;
    case ScalarType::Int16:
    case ScalarType::UInt16: return 2;
    case ScalarType::Int32:
    case ScalarType::UInt32:
    case ScalarType::Float32: return 4;
    case ScalarType::Int64:
    case ScalarType::UInt64:
    case ScalarType::Float64: return 8;
  }
  return 0;
}

constexpr bool isFloatType(ScalarType t) noexcept { return t == ScalarType::Float32 || t == ScalarType::Float64; }

constexpr bool isSignedInteger(ScalarType t) noexcept {
  return t == ScalarType::Int8 || t == ScalarType::Int16 || t == ScalarType::Int32 || t == ScalarType::Int64;
}

template <typename T>
inline T loadUnaligned(const uint8_t* p) noexcept {
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}

inline double loadAsDouble(const uint8_t* p, ScalarType t) noexcept {
  switch (t) {
    case ScalarType::Int8: return loadUnaligned<int8_t>(p);
    case ScalarType::UInt8: return loadUnaligned<uint8_t>(p);
    case ScalarType::Int16: return loadUnaligned<int16_t>(p);
    case ScalarType::UInt16: return loadUnaligned<uint16_t>(p);
    case ScalarType::Int32: return loadUnaligned<int32_t>(p);
    case ScalarType::UInt32: return loadUnaligned<uint32_t>(p);
    case ScalarType::Int64: return static_cast<double>(loadUnaligned<int64_t>(p));
    case ScalarType::UInt64: return static_cast<double>(loadUnaligned<uint64_t>(p));
    case ScalarType::Float32: return loadUnaligned<float>(p);
    case ScalarType::Float64: return loadUnaligned<double>(p);
  }
  return 0.0;
}

/// Category value: integers keep their low 32 bits (so -1 stays distinct);
/// floats are rounded; NaN / Inf become 0.
inline LabelValue loadAsLabel(const uint8_t* p, ScalarType t) noexcept {
  switch (t) {
    case ScalarType::Int8: return static_cast<LabelValue>(loadUnaligned<int8_t>(p));
    case ScalarType::UInt8: return loadUnaligned<uint8_t>(p);
    case ScalarType::Int16: return static_cast<LabelValue>(loadUnaligned<int16_t>(p));
    case ScalarType::UInt16: return loadUnaligned<uint16_t>(p);
    case ScalarType::Int32: return static_cast<LabelValue>(loadUnaligned<int32_t>(p));
    case ScalarType::UInt32: return loadUnaligned<uint32_t>(p);
    case ScalarType::Int64: return static_cast<LabelValue>(loadUnaligned<int64_t>(p));
    case ScalarType::UInt64: return static_cast<LabelValue>(loadUnaligned<uint64_t>(p));
    case ScalarType::Float32:
    case ScalarType::Float64: {
      const double v = loadAsDouble(p, t);
      if (!std::isfinite(v) || std::fabs(v) > 9.0e18) return 0;
      return static_cast<LabelValue>(static_cast<int64_t>(std::llround(v)));
    }
  }
  return 0;
}

/// PCL packs colours into 32 bits: 0xAARRGGBB (the "rgb" field uses the same
/// layout, usually in a float's bit pattern; its alpha byte is ignored).
inline Rgba8 unpackArgb(uint32_t bits, bool useAlpha) noexcept {
  return Rgba8{static_cast<uint8_t>(bits >> 16), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits),
               useAlpha ? static_cast<uint8_t>(bits >> 24) : uint8_t{255}};
}

}  // namespace pointloom::io
