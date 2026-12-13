#pragma once

// Deterministic per-record values used by the generated test files and by the
// PCL / Open3D fixtures (tests/fixtures/README.md documents the same
// formulas). Every value is exactly representable in float32, so decoded
// results can be compared exactly.

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "io/CloudDecoder.hpp"
#include "pointloom/data/PointLayout.hpp"
#include "support/PcdTestWriter.hpp"

namespace pointloom::test {

inline double refX(uint64_t i) { return 0.25 * static_cast<double>(i % 64); }
inline double refY(uint64_t i) { return 0.5 * static_cast<double>((i / 64) % 64); }
inline double refZ(uint64_t i) { return 0.125 * static_cast<double>(i % 16) - 1.0; }
inline uint32_t refIntensity(uint64_t i) { return static_cast<uint32_t>((i * 7) % 251); }
inline uint32_t refRed(uint64_t i) { return static_cast<uint32_t>((i * 37 + 11) % 256); }
inline uint32_t refGreen(uint64_t i) { return static_cast<uint32_t>((i * 91 + 7) % 256); }
inline uint32_t refBlue(uint64_t i) { return static_cast<uint32_t>((i * 13 + 3) % 256); }
inline uint32_t refAlpha(uint64_t i) { return static_cast<uint32_t>((i * 5) % 256); }
/// PCL's PointXYZRGB keeps alpha = 255, so many "rgb" floats are NaN bit patterns.
inline uint32_t refRgbBits(uint64_t i) { return 0xFF000000u | (refRed(i) << 16) | (refGreen(i) << 8) | refBlue(i); }
inline uint32_t refRgbaBits(uint64_t i) { return (refAlpha(i) << 24) | (refRed(i) << 16) | (refGreen(i) << 8) | refBlue(i); }
inline uint32_t refLabel(uint64_t i) { return static_cast<uint32_t>(i % 7); }

struct ReferenceCloud {
  Vec3d base{0.0, 0.0, 0.0};
  /// Records 3, 13, 23, ... get x = NaN; 6, 16, ... y = +Inf; 8, 18, ... z = -Inf
  /// (float coordinates only).
  bool invalidPoints = false;

  bool valid(uint64_t i) const noexcept {
    if (!invalidPoints) return true;
    const uint64_t r = i % 10;
    return r != 3 && r != 6 && r != 8;
  }

  Vec3d xyz(uint64_t i) const noexcept { return {base.x + refX(i), base.y + refY(i), base.z + refZ(i)}; }

  /// Value for field `name`, element `e`, record `i`.
  double value(const std::string& name, uint64_t i, uint32_t e) const {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    if (name == "x") return invalidPoints && i % 10 == 3 ? nan : xyz(i).x;
    if (name == "y") return invalidPoints && i % 10 == 6 ? inf : xyz(i).y;
    if (name == "z") return invalidPoints && i % 10 == 8 ? -inf : xyz(i).z;
    if (name == "intensity" || name == "i" || name == "reflectance") return refIntensity(i);
    if (name == "rgb") return refRgbBits(i);
    if (name == "rgba") return refRgbaBits(i);
    if (name == "r") return refRed(i);
    if (name == "g") return refGreen(i);
    if (name == "b") return refBlue(i);
    if (name == "label" || name == "classification" || name == "class") return refLabel(i);
    if (name == "cluster_id") return static_cast<double>(i % 5);
    if (name == "ring") return static_cast<double>(i % 32);
    if (name == "timestamp") return 1700000000.0 + 0.5 * static_cast<double>(i);
    if (name == "normal") return e == 0 ? 0.5 : (e == 1 ? -0.25 : 0.125 * static_cast<double>(i % 8));
    return 0.0;
  }

  ValueFn valueFn(const PcdSpec& spec) const {
    return [this, &spec](uint64_t i, size_t f, uint32_t e) { return value(spec.fields[f].name, i, e); };
  }
};

/// Plain-memory display buffers sized from a plan.
struct DisplayBuffers {
  std::vector<PackedPosition> positions;
  std::vector<IntensityValue> intensity;
  std::vector<Rgba8> rgba;
  std::vector<LabelValue> label;

  io::DecodeTarget target(const io::DecodePlan& plan) {
    const auto n = static_cast<size_t>(plan.capacity);
    positions.assign(n, PackedPosition{-1.0f, -1.0f, -1.0f});
    intensity.assign(plan.intensity ? n : 0, -1.0f);
    rgba.assign(plan.rgba ? n : 0, Rgba8{1, 2, 3, 4});
    label.assign(plan.label ? n : 0, 0xDEADBEEFu);
    io::DecodeTarget t;
    t.capacity = plan.capacity;
    t.positions = positions.data();
    t.intensity = plan.intensity ? intensity.data() : nullptr;
    t.rgba = plan.rgba ? rgba.data() : nullptr;
    t.label = plan.label ? label.data() : nullptr;
    return t;
  }
};

/// Reads the header and decodes `path` into `buffers`.
inline io::DecodeResult decodeFile(const std::filesystem::path& path, DisplayBuffers& buffers,
                                   io::DecodeOptions options = {}, io::PcdHeader* headerOut = nullptr) {
  io::CloudHeader header;
  const io::ReadError e = io::readCloudHeader(path, header);
  if (!e.ok()) {
    io::DecodeResult r;
    r.error = e;
    return r;
  }
  const io::DecodePlan plan = io::planDecode(header, options.maxLoadedPoints);
  const io::DecodeTarget target = buffers.target(plan);
  io::DecodeResult r = io::decodeCloud(path, header, target, options, nullptr);
  if (headerOut != nullptr) *headerOut = std::move(header.layout);
  return r;
}

}  // namespace pointloom::test
