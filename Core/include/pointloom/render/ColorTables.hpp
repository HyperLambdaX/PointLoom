#pragma once

// Colour ramps and palettes (SPEC 8.6). They are defined once, here: the GPU
// backend uploads these tables at start-up and the App draws the colour legend
// from samples the core puts into the UI snapshot. Every colour is
// sRGB-encoded and used as is, without linearisation (SPEC 7.4).

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "pointloom/Facade.hpp"
#include "pointloom/Types.hpp"

namespace pointloom::color {

inline constexpr size_t kRampSize = 256;
inline constexpr size_t kCategoricalSize = 64;
inline constexpr size_t kAsprsSize = 256;

/// Height uses Turbo (Google, Apache-2.0, see Core/third_party/turbo) between
/// these positions: its darkest purple and darkest red vanish on the dark
/// viewport background.
inline constexpr double kHeightRampStart = 0.09;
inline constexpr double kHeightRampEnd = 0.93;
/// Intensity is grey from this sRGB value up to white; black would vanish on
/// the background.
inline constexpr double kIntensityRampFloor = 0.35;

using Ramp = std::array<Color8, kRampSize>;
using CategoricalPalette = std::array<Color8, kCategoricalSize>;
using AsprsPalette = std::array<Color8, kAsprsSize>;

/// Height ramp, low to high.
const Ramp& heightRamp() noexcept;
/// Intensity ramp, low to high.
const Ramp& intensityRamp() noexcept;
/// Fixed categorical palette: a label value v uses entry v % kCategoricalSize.
/// Neighbouring values get very different hues.
const CategoricalPalette& categoricalPalette() noexcept;
/// ASPRS classes 0-255: 0 and 1 grey, 13-16 (ground wire, conductor, tower,
/// insulator) prominent, the other standard classes in customary colours.
/// Reserved and user-definable classes use the categorical palette.
const AsprsPalette& asprsPalette() noexcept;

/// Linear interpolation in the ramp; t is clamped to [0, 1], NaN counts as 0.
Color8 sampleRamp(const Ramp& ramp, double t) noexcept;
/// `count` evenly spaced samples from the low end to the high end (count >= 2).
std::vector<Color8> rampSamples(const Ramp& ramp, size_t count);
/// Colour of a label value; ASPRS values above 255 use the categorical palette.
Color8 labelColor(LabelPalette palette, uint32_t value) noexcept;
/// By Cloud: a stable colour per file.
Color8 cloudColor(FileId file) noexcept;

}  // namespace pointloom::color
