#include "pointloom/render/ColorTables.hpp"

#include <algorithm>
#include <cmath>

namespace pointloom::color {
namespace turbo {
// Google's Turbo look-up tables (Apache-2.0), vendored unmodified; see
// Core/third_party/turbo. Defines turbo_srgb_floats[256][3] and
// turbo_srgb_bytes[256][3] inside this namespace.
#include "turbo_colormap.c"
}  // namespace turbo

namespace {

uint8_t toByte(double v) noexcept {
  return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
}

/// Turbo at position u in [0, 1], interpolated between the 256 entries.
Color8 turboAt(double u) noexcept {
  const double x = std::clamp(u, 0.0, 1.0) * 255.0;
  const auto i = static_cast<size_t>(std::min(std::floor(x), 254.0));
  const double f = x - static_cast<double>(i);
  const float* a = turbo::turbo_srgb_floats[i];
  const float* b = turbo::turbo_srgb_floats[i + 1];
  return {toByte(a[0] + (b[0] - a[0]) * f), toByte(a[1] + (b[1] - a[1]) * f), toByte(a[2] + (b[2] - a[2]) * f)};
}

Color8 fromHsv(double h, double s, double v) noexcept {
  h -= std::floor(h);
  const double hh = h * 6.0;
  const int sector = static_cast<int>(hh) % 6;
  const double f = hh - std::floor(hh);
  const double p = v * (1.0 - s);
  const double q = v * (1.0 - s * f);
  const double t = v * (1.0 - s * (1.0 - f));
  double r = v, g = t, b = p;
  switch (sector) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
  }
  return {toByte(r), toByte(g), toByte(b)};
}

Ramp makeHeightRamp() noexcept {
  Ramp ramp{};
  for (size_t k = 0; k < kRampSize; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(kRampSize - 1);
    ramp[k] = turboAt(kHeightRampStart + (kHeightRampEnd - kHeightRampStart) * t);
  }
  return ramp;
}

Ramp makeIntensityRamp() noexcept {
  Ramp ramp{};
  for (size_t k = 0; k < kRampSize; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(kRampSize - 1);
    const uint8_t v = toByte(kIntensityRampFloor + (1.0 - kIntensityRampFloor) * t);
    ramp[k] = {v, v, v};
  }
  return ramp;
}

CategoricalPalette makeCategorical() noexcept {
  // Hues step by the golden ratio, so consecutive values differ strongly;
  // saturation and brightness alternate to separate the hues that come round
  // again. Bright enough for the dark background.
  CategoricalPalette palette{};
  constexpr double kGolden = 0.618033988749894848;
  for (size_t i = 0; i < kCategoricalSize; ++i) {
    const double hue = 0.07 + static_cast<double>(i) * kGolden;
    const double saturation = i % 2 == 0 ? 0.75 : 0.50;
    const double value = i % 4 < 2 ? 0.95 : 0.80;
    palette[i] = fromHsv(hue, saturation, value);
  }
  return palette;
}

AsprsPalette makeAsprs() noexcept {
  const CategoricalPalette& categorical = categoricalPalette();
  AsprsPalette palette{};
  for (size_t v = 0; v < kAsprsSize; ++v) palette[v] = categorical[v % kCategoricalSize];
  // ASPRS standard classes (LAS 1.4 R15). 8 and 12 are reserved.
  palette[0] = {140, 140, 140};   // Created, Never Classified
  palette[1] = {190, 190, 190};   // Unclassified
  palette[2] = {181, 142, 96};    // Ground
  palette[3] = {150, 214, 102};   // Low Vegetation
  palette[4] = {76, 182, 72};     // Medium Vegetation
  palette[5] = {38, 140, 60};     // High Vegetation
  palette[6] = {232, 140, 64};    // Building
  palette[7] = {150, 90, 170};    // Low Point (Noise)
  palette[9] = {66, 133, 244};    // Water
  palette[10] = {160, 120, 80};   // Rail
  palette[11] = {128, 128, 150};  // Road Surface
  palette[13] = {0, 230, 230};    // Wire - Guard (Shield)
  palette[14] = {255, 221, 0};    // Wire - Conductor (Phase)
  palette[15] = {255, 48, 48};    // Transmission Tower
  palette[16] = {255, 64, 224};   // Wire-Structure Connector (e.g. Insulator)
  palette[17] = {196, 170, 120};  // Bridge Deck
  palette[18] = {184, 100, 214};  // High Noise
  palette[19] = {240, 176, 88};   // Overhead Structure
  palette[20] = {150, 128, 96};   // Ignored Ground
  palette[21] = {232, 242, 255};  // Snow
  palette[22] = {110, 110, 110};  // Temporal Exclusion
  return palette;
}

}  // namespace

const Ramp& heightRamp() noexcept {
  static const Ramp ramp = makeHeightRamp();
  return ramp;
}

const Ramp& intensityRamp() noexcept {
  static const Ramp ramp = makeIntensityRamp();
  return ramp;
}

const CategoricalPalette& categoricalPalette() noexcept {
  static const CategoricalPalette palette = makeCategorical();
  return palette;
}

const AsprsPalette& asprsPalette() noexcept {
  static const AsprsPalette palette = makeAsprs();
  return palette;
}

Color8 sampleRamp(const Ramp& ramp, double t) noexcept {
  if (!(t >= 0.0)) t = 0.0;  // also NaN
  if (t > 1.0) t = 1.0;
  const double x = t * static_cast<double>(kRampSize - 1);
  const auto i = static_cast<size_t>(std::min(std::floor(x), static_cast<double>(kRampSize - 2)));
  const double f = x - static_cast<double>(i);
  const Color8 a = ramp[i];
  const Color8 b = ramp[i + 1];
  auto mix = [f](uint8_t p, uint8_t q) {
    return static_cast<uint8_t>(std::lround(static_cast<double>(p) + (static_cast<double>(q) - p) * f));
  };
  return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b)};
}

std::vector<Color8> rampSamples(const Ramp& ramp, size_t count) {
  count = std::max<size_t>(count, 2);
  std::vector<Color8> samples(count);
  for (size_t k = 0; k < count; ++k) {
    samples[k] = sampleRamp(ramp, static_cast<double>(k) / static_cast<double>(count - 1));
  }
  return samples;
}

Color8 labelColor(LabelPalette palette, uint32_t value) noexcept {
  if (palette == LabelPalette::Asprs && value < kAsprsSize) return asprsPalette()[value];
  return categoricalPalette()[value % kCategoricalSize];
}

Color8 cloudColor(FileId file) noexcept { return categoricalPalette()[file % kCategoricalSize]; }

}  // namespace pointloom::color
