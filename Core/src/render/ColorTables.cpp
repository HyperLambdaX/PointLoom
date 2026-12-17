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

Ramp makeHeightRamp(CanvasTheme canvasTheme) noexcept {
  Ramp ramp{};
  for (size_t k = 0; k < kRampSize; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(kRampSize - 1);
    if (canvasTheme == CanvasTheme::Dark) {
      ramp[k] = turboAt(kHeightRampStart + (kHeightRampEnd - kHeightRampStart) * t);
      continue;
    }
    // Light canvas: use Turbo's deeper ends and gently darken high-luminance
    // cyan/yellow segments so they remain legible on soft light grey.
    const Color8 c = turboAt(0.03 + 0.94 * t);
    const double r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    const double lum = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    const double scale = lum > 0.56 ? (0.56 + (lum - 0.56) * 0.28) / lum : 1.0;
    ramp[k] = {toByte(r * scale), toByte(g * scale), toByte(b * scale)};
  }
  return ramp;
}

Ramp makeIntensityRamp(CanvasTheme canvasTheme) noexcept {
  Ramp ramp{};
  for (size_t k = 0; k < kRampSize; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(kRampSize - 1);
    const double level = canvasTheme == CanvasTheme::Dark
                             ? kIntensityRampFloor + (1.0 - kIntensityRampFloor) * t
                             : kLightIntensityLow + (kLightIntensityHigh - kLightIntensityLow) * t;
    const uint8_t v = toByte(level);
    ramp[k] = {v, v, v};
  }
  return ramp;
}

CategoricalPalette makeCategorical(CanvasTheme canvasTheme) noexcept {
  // Hues step by the golden ratio, so consecutive values differ strongly;
  // saturation and brightness alternate to separate the hues that come round
  // again. Keep the same hue per index across themes while tuning contrast.
  CategoricalPalette palette{};
  constexpr double kGolden = 0.618033988749894848;
  for (size_t i = 0; i < kCategoricalSize; ++i) {
    const double hue = 0.07 + static_cast<double>(i) * kGolden;
    if (canvasTheme == CanvasTheme::Dark) {
      const double saturation = i % 2 == 0 ? 0.75 : 0.50;
      const double value = i % 4 < 2 ? 0.95 : 0.80;
      palette[i] = fromHsv(hue, saturation, value);
      continue;
    }
    const double h = hue - std::floor(hue);
    const double saturation = i % 2 == 0 ? 0.80 : 0.72;
    double value = i % 4 < 2 ? 0.82 : 0.78;
    // Yellow and lime appear lighter at the same HSV value.
    if (h > 0.11 && h < 0.44) value *= 0.84;
    palette[i] = fromHsv(hue, saturation, value);
  }
  return palette;
}

AsprsPalette makeAsprs(CanvasTheme canvasTheme, const CategoricalPalette& categorical) noexcept {
  AsprsPalette palette{};
  for (size_t v = 0; v < kAsprsSize; ++v) palette[v] = categorical[v % kCategoricalSize];
  // ASPRS standard classes (LAS 1.4 R15). 8 and 12 are reserved.
  if (canvasTheme == CanvasTheme::Light) {
    palette[0] = {120, 120, 120};   // Created, Never Classified
    palette[1] = {92, 92, 98};      // Unclassified
    palette[2] = {138, 96, 52};     // Ground
    palette[3] = {82, 148, 44};     // Low Vegetation
    palette[4] = {42, 134, 42};     // Medium Vegetation
    palette[5] = {20, 102, 40};     // High Vegetation
    palette[6] = {196, 98, 28};     // Building
    palette[7] = {126, 62, 148};    // Low Point (Noise)
    palette[9] = {34, 98, 206};     // Water
    palette[10] = {124, 84, 48};    // Rail
    palette[11] = {88, 90, 114};    // Road Surface
    palette[13] = {0, 144, 158};    // Wire - Guard (Shield)
    palette[14] = {192, 134, 0};    // Wire - Conductor (Phase)
    palette[15] = {210, 32, 32};    // Transmission Tower
    palette[16] = {184, 30, 168};   // Wire-Structure Connector (e.g. Insulator)
    palette[17] = {146, 118, 68};   // Bridge Deck
    palette[18] = {148, 64, 178};   // High Noise
    palette[19] = {186, 116, 28};   // Overhead Structure
    palette[20] = {112, 92, 64};    // Ignored Ground
    palette[21] = {104, 132, 168};  // Snow
    palette[22] = {84, 84, 84};     // Temporal Exclusion
    return palette;
  }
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

Theme makeTheme(CanvasTheme canvasTheme) noexcept {
  Theme t{};
  if (canvasTheme == CanvasTheme::Dark) {
    t.background = {{0x1C, 0x1F, 0x26}, {0x0E, 0x10, 0x14}};
    t.markerPrimary = {250, 250, 250};
    t.markerHalo = {16, 18, 22};
    t.axisColors = {{{236, 84, 84}, {104, 206, 104}, {92, 152, 255}}};
  } else {
    t.background = {{0xD9, 0xDC, 0xE1}, {0xCC, 0xD0, 0xD7}};
    t.markerPrimary = {38, 42, 50};
    t.markerHalo = {248, 249, 251};
    t.axisColors = {{{210, 46, 46}, {32, 148, 56}, {36, 104, 224}}};
  }
  t.heightRamp = makeHeightRamp(canvasTheme);
  t.intensityRamp = makeIntensityRamp(canvasTheme);
  t.categorical = makeCategorical(canvasTheme);
  t.asprs = makeAsprs(canvasTheme, t.categorical);
  return t;
}

}  // namespace

const Theme& theme(CanvasTheme canvasTheme) noexcept {
  static const Theme dark = makeTheme(CanvasTheme::Dark);
  static const Theme light = makeTheme(CanvasTheme::Light);
  return canvasTheme == CanvasTheme::Light ? light : dark;
}

const Ramp& heightRamp(CanvasTheme canvasTheme) noexcept { return theme(canvasTheme).heightRamp; }

const Ramp& intensityRamp(CanvasTheme canvasTheme) noexcept { return theme(canvasTheme).intensityRamp; }

const CategoricalPalette& categoricalPalette(CanvasTheme canvasTheme) noexcept {
  return theme(canvasTheme).categorical;
}

const AsprsPalette& asprsPalette(CanvasTheme canvasTheme) noexcept { return theme(canvasTheme).asprs; }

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

Color8 labelColor(LabelPalette palette, uint32_t value, CanvasTheme canvasTheme) noexcept {
  if (palette == LabelPalette::Asprs && value < kAsprsSize) return asprsPalette(canvasTheme)[value];
  return categoricalPalette(canvasTheme)[value % kCategoricalSize];
}

Color8 cloudColor(FileId file, CanvasTheme canvasTheme) noexcept {
  return categoricalPalette(canvasTheme)[file % kCategoricalSize];
}

}  // namespace pointloom::color
