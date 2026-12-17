// Colour modes, ramps, palettes and the legend (SPEC 8.6), and the exact
// label counts behind the Label legend.

#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <set>

#include "data/LabelHistogram.hpp"
#include "pointloom/render/ColorTables.hpp"
#include "support/ReferenceCloud.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;

namespace {

double luminance(Color8 c) {
  auto lin = [](uint8_t v) {
    const double x = v / 255.0;
    return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

bool same(Color8 a, Color8 b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

int distance(Color8 a, Color8 b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b); }

}  // namespace

// ---- Tables ---------------------------------------------------------------------

TEST_CASE("the height ramp is Turbo with both dark ends trimmed", "[color]") {
  const color::Ramp& ramp = color::heightRamp();
  // Blue at the low end, red at the high end, green-yellow in the middle.
  CHECK(ramp.front().b > ramp.front().r);
  CHECK(ramp.back().r > ramp.back().b);
  CHECK(ramp[128].g > 200);
  // Both ends stay visible on the dark background (#1C1F26, luminance ~0.014):
  // untrimmed Turbo starts at luminance 0.014, the same as the background.
  const double background = luminance(Color8{0x1C, 0x1F, 0x26});
  CHECK((luminance(ramp.front()) + 0.05) / (background + 0.05) > 2.3);
  CHECK((luminance(ramp.back()) + 0.05) / (background + 0.05) > 2.3);
}

TEST_CASE("the intensity ramp is grey from a visible floor to white", "[color]") {
  const color::Ramp& ramp = color::intensityRamp();
  CHECK(ramp.front().r == ramp.front().g);
  CHECK(ramp.front().r == static_cast<uint8_t>(std::lround(color::kIntensityRampFloor * 255.0)));
  CHECK(same(ramp.back(), Color8{255, 255, 255}));
  for (size_t i = 1; i < ramp.size(); ++i) CHECK(ramp[i].r >= ramp[i - 1].r);
}

TEST_CASE("ramp sampling interpolates, clamps and treats NaN as the low end", "[color]") {
  const color::Ramp& ramp = color::heightRamp();
  CHECK(same(color::sampleRamp(ramp, 0.0), ramp.front()));
  CHECK(same(color::sampleRamp(ramp, 1.0), ramp.back()));
  CHECK(same(color::sampleRamp(ramp, -3.0), ramp.front()));
  CHECK(same(color::sampleRamp(ramp, 7.0), ramp.back()));
  CHECK(same(color::sampleRamp(ramp, std::numeric_limits<double>::quiet_NaN()), ramp.front()));
  const std::vector<Color8> samples = color::rampSamples(ramp, 32);
  REQUIRE(samples.size() == 32);
  CHECK(same(samples.front(), ramp.front()));
  CHECK(same(samples.back(), ramp.back()));
}

TEST_CASE("neighbouring label values get clearly different colours", "[color][label]") {
  const color::CategoricalPalette& palette = color::categoricalPalette();
  std::set<uint32_t> distinct;
  for (size_t i = 0; i < palette.size(); ++i) {
    distinct.insert(uint32_t{palette[i].r} << 16 | uint32_t{palette[i].g} << 8 | palette[i].b);
    CHECK(distance(palette[i], palette[(i + 1) % palette.size()]) > 90);
  }
  CHECK(distinct.size() == palette.size());
  // Values repeat the palette; By Cloud uses it too.
  CHECK(same(color::labelColor(LabelPalette::Categorical, 3), color::labelColor(LabelPalette::Categorical, 3 + 64)));
}

TEST_CASE("the ASPRS preset greys out 0 and 1 and makes 13-16 stand out", "[color][label]") {
  const Color8 never = color::labelColor(LabelPalette::Asprs, 0);
  const Color8 unclassified = color::labelColor(LabelPalette::Asprs, 1);
  CHECK((never.r == never.g && never.g == never.b));
  CHECK((unclassified.r == unclassified.g && unclassified.g == unclassified.b));
  // Ground wire, conductor, tower and insulator: saturated and mutually distinct.
  for (uint32_t a = 13; a <= 16; ++a) {
    const Color8 c = color::labelColor(LabelPalette::Asprs, a);
    CHECK(std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}) > 150);
    for (uint32_t b = a + 1; b <= 16; ++b) CHECK(distance(c, color::labelColor(LabelPalette::Asprs, b)) > 150);
  }
  // Above 255 the categorical palette takes over.
  CHECK(same(color::labelColor(LabelPalette::Asprs, 300), color::labelColor(LabelPalette::Categorical, 300)));
}

// ---- Label counts ---------------------------------------------------------------

TEST_CASE("label counts are exact, sorted and bounded", "[color][label]") {
  LabelHistogram h;
  for (int i = 0; i < 1000; ++i) h.add(2);
  h.add(16);  // one rare point
  for (int i = 0; i < 5; ++i) h.add(70000);
  h.add(70000 + 1);
  h.add(65535);
  const std::vector<LabelCount> counts = h.counts();
  REQUIRE(counts.size() == 5);
  CHECK(counts[0].value == 2);
  CHECK(counts[0].points == 1000);
  CHECK(counts[1].value == 16);
  CHECK(counts[1].points == 1);
  CHECK(counts[2].value == 65535);
  CHECK(counts[3].value == 70000);
  CHECK(counts[3].points == 5);
  CHECK(counts[4].value == 70001);
  CHECK(h.untracked() == 0);

  // Too many distinct large values: the rest is counted, not listed.
  LabelHistogram many;
  const auto cap = static_cast<uint32_t>(LabelHistogram::kMaxSparseValues);
  for (uint32_t v = 0; v < cap + 10; ++v) many.add(1'000'000 + v);
  CHECK(many.counts().size() == cap);
  CHECK(many.untracked() == 10);
}

TEST_CASE("the decoder counts labels over every point, even a subset load", "[color][label][pcd]") {
  TempDir dir;
  std::vector<TestPoint> points = gridCloud({100.0, 200.0, 5.0}, 64, 64, 0.5);  // 4096 points
  for (size_t i = 0; i < points.size(); ++i) points[i].label = i % 2 == 0 ? 2 : 5;
  points[1234].label = 16;  // a single insulator point
  writeTestCloud(dir.file("labels.pcd"), points, {false, false, true});

  for (const uint64_t maxPoints : {std::numeric_limits<uint64_t>::max(), uint64_t{1024}}) {
    DisplayBuffers buffers;
    io::DecodeOptions options;
    options.maxLoadedPoints = maxPoints;
    const io::DecodeResult r = decodeFile(dir.file("labels.pcd"), buffers, options);
    REQUIRE(r.ok());
    INFO("max points " << maxPoints << ", loaded " << r.stats.loadedPointCount);
    REQUIRE(r.stats.labelCounts.size() == 3);
    CHECK(r.stats.labelCounts[0].value == 2);
    CHECK(r.stats.labelCounts[0].points == 2047);
    CHECK(r.stats.labelCounts[1].value == 5);
    CHECK(r.stats.labelCounts[1].points == 2048);
    CHECK(r.stats.labelCounts[2].value == 16);
    CHECK(r.stats.labelCounts[2].points == 1);
  }
}

TEST_CASE("points with invalid coordinates are not counted", "[color][label][pcd]") {
  TempDir dir;
  PcdSpec spec;
  spec.width = 100;
  spec.fields = {{"x", 'F', 4, 1}, {"y", 'F', 4, 1}, {"z", 'F', 4, 1}, {"label", 'U', 2, 1}};
  ReferenceCloud ref;
  ref.invalidPoints = true;  // 30 of every 100 records
  writePcd(dir.file("c.pcd"), spec, ref.valueFn(spec));
  DisplayBuffers buffers;
  const io::DecodeResult r = decodeFile(dir.file("c.pcd"), buffers);
  REQUIRE(r.ok());
  uint64_t total = 0;
  for (const LabelCount& c : r.stats.labelCounts) total += c.points;
  CHECK(total == r.stats.validPointCount);
  CHECK(total == 70);
}

TEST_CASE("the synthetic scene has classes, intensity and colours", "[color][synthetic]") {
  SyntheticCloudSpec spec;
  spec.pointCount = 20000;
  std::vector<PackedPosition> positions(spec.pointCount);
  std::vector<IntensityValue> intensity(spec.pointCount);
  std::vector<Rgba8> rgba(spec.pointCount);
  std::vector<LabelValue> label(spec.pointCount);
  SyntheticTarget target;
  target.positions = positions.data();
  target.intensity = intensity.data();
  target.rgba = rgba.data();
  target.label = label.data();
  const auto stats = generateSyntheticCloud(spec, target, nullptr);
  REQUIRE(stats);
  std::set<uint32_t> classes;
  uint64_t counted = 0;
  for (const LabelCount& c : stats->labelCounts) {
    classes.insert(c.value);
    counted += c.points;
  }
  CHECK(counted == spec.pointCount);
  CHECK(classes == std::set<uint32_t>{2, 4, 5, 14, 15, 16});
  REQUIRE(stats->intensityLo);
  CHECK(*stats->intensityLo < *stats->intensityHi);
  // Positions are what they always were.
  std::vector<PackedPosition> plain(spec.pointCount);
  REQUIRE(generateSyntheticCloud(spec, plain.data(), nullptr));
  CHECK(std::memcmp(plain.data(), positions.data(), plain.size() * sizeof(PackedPosition)) == 0);
}

// ---- Colour modes in the engine -----------------------------------------------------

TEST_CASE("each cloud uses the preferred mode when it has the attribute (SPEC 8.6)", "[color][engine]") {
  ViewFixture f;
  // "a" has colours and intensity, "b" only intensity, "c" nothing but x y z.
  std::vector<TestPoint> points = gridCloud({500000.0, 3500000.0, 40.0}, 8, 8, 1.0);
  for (size_t i = 0; i < points.size(); ++i) points[i].intensity = static_cast<float>(i);
  writeTestCloud(f.file("a.pcd"), points, {true, true, false});
  writeTestCloud(f.file("b.pcd"), points, {true, false, false});
  writeTestCloud(f.file("c.pcd"), points, {false, false, false});
  f.openFolder();

  // Initially RGB is preferred: a file with colours shows them, others Height.
  CHECK(f.snap().colorMode == ColorMode::Rgb);
  CHECK(f.snap().hasColors);
  CHECK(f.snap().hasIntensity);
  CHECK_FALSE(f.snap().hasLabels);
  f.select("c.pcd");
  CHECK(f.snap().colorMode == ColorMode::Height);
  CHECK_FALSE(f.snap().hasColors);

  // Choosing Intensity on a file without it: a notice, but the choice is kept.
  const uint64_t serial = f.snap().hud.toast.serial;
  CHECK(f.key(Key::Digit2));
  CHECK(f.snap().hud.toast.kind == ToastKind::NoIntensity);
  CHECK(f.snap().hud.toast.serial > serial);
  CHECK(f.snap().colorMode == ColorMode::Height);
  f.select("b.pcd");
  CHECK(f.snap().colorMode == ColorMode::Intensity);
  f.select("a.pcd");
  CHECK(f.snap().colorMode == ColorMode::Intensity);
  CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).colorMode == ColorMode::Intensity);

  // Label on files without labels: RGB when there are colours, else Height.
  CHECK(f.key(Key::Digit4));
  CHECK(f.snap().hud.toast.kind == ToastKind::NoLabels);
  CHECK(f.snap().colorMode == ColorMode::Rgb);
  f.select("b.pcd");
  CHECK(f.snap().colorMode == ColorMode::Height);

  // The preference survives a new workspace (SPEC 8.3).
  CHECK(f.key(Key::Digit5));
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().colorMode == ColorMode::ByCloud);
}

TEST_CASE("the legend spans the shared range and lists the classes", "[color][engine]") {
  ViewFixture f;
  std::vector<TestPoint> points = gridCloud({500000.0, 3500000.0, 0.0}, 50, 40, 0.5);  // 2000 points
  for (size_t i = 0; i < points.size(); ++i) {
    points[i].xyz.z = 10.0 + static_cast<double>(i % 100) * 0.2;  // z from 10 to 29.8
    points[i].intensity = static_cast<float>(i % 1000);
    points[i].label = i % 3 == 0 ? 14 : 2;
  }
  points[7].label = 16;
  writeTestCloud(f.file("wires.pcd"), points, {true, false, true});
  f.openFolder();

  CHECK(f.key(Key::Digit1));
  UiSnapshot s = f.snap();
  REQUIRE(s.legend.mode == ColorMode::Height);
  REQUIRE(s.legend.available);
  const DisplayCloud& cloud = *f.impl().displayedCloud();
  CHECK(s.legend.low == cloud.stats.robustBounds.min.z);
  CHECK(s.legend.high == cloud.stats.robustBounds.max.z);
  CHECK(s.legend.ramp.size() == 32);
  CHECK(same(s.legend.ramp.front(), color::heightRamp().front()));
  // The ramp ends in the cloud's local z match the legend's world values.
  const RenderSceneSnapshot frame = buildRenderSnapshot(*f.engine);
  CHECK(frame.clouds.at(0).heightLowLocal == static_cast<float>(s.legend.low - cloud.stats.origin.z));
  CHECK(frame.clouds.at(0).heightHighLocal == static_cast<float>(s.legend.high - cloud.stats.origin.z));

  CHECK(f.key(Key::Digit2));
  s = f.snap();
  REQUIRE(s.legend.mode == ColorMode::Intensity);
  REQUIRE(s.legend.available);
  CHECK(s.legend.low == *cloud.stats.intensityLo);
  CHECK(s.legend.high == *cloud.stats.intensityHi);
  CHECK(same(s.legend.ramp.back(), Color8{255, 255, 255}));

  CHECK(f.key(Key::Digit4));
  s = f.snap();
  REQUIRE(s.legend.mode == ColorMode::Label);
  CHECK_FALSE(s.legend.available);
  REQUIRE(s.legend.classes.size() == 3);
  CHECK(s.legend.classes[0].value == 2);
  CHECK(s.legend.classes[1].value == 14);
  CHECK(s.legend.classes[2].value == 16);
  CHECK(s.legend.classes[2].points == 1);
  CHECK(same(s.legend.classes[1].color, color::labelColor(LabelPalette::Categorical, 14)));
  CHECK(s.labelPalette == LabelPalette::Automatic);  // a PCD: categorical
  CHECK(s.legend.labelPalette == LabelPalette::Categorical);
  f.engine->setLabelPalette(LabelPalette::Asprs);
  s = f.snap();
  CHECK(s.labelPalette == LabelPalette::Asprs);
  CHECK(s.legend.labelPalette == LabelPalette::Asprs);
  CHECK(same(s.legend.classes[1].color, color::labelColor(LabelPalette::Asprs, 14)));
  CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).labelPalette == LabelPalette::Asprs);
}

TEST_CASE("point size: 1-8 pt, round once larger than 3 px", "[color][engine]") {
  ViewFixture f;
  writeTestCloud(f.file("a.pcd"), gridCloud({0.0, 0.0, 0.0}, 4, 4, 1.0));
  f.openFolder();
  f.engine->setPointSize(1.0f);
  RenderSceneSnapshot s = buildRenderSnapshot(*f.engine);
  CHECK(s.pointSizePx == 2.0f);  // 1 pt at 2x
  CHECK_FALSE(s.roundPoints);
  f.engine->setPointSize(2.0f);
  s = buildRenderSnapshot(*f.engine);
  CHECK(s.pointSizePx == 4.0f);
  CHECK(s.roundPoints);
  f.engine->setViewport(1600, 1000, 1.0f);  // a non-Retina screen: 2 pt = 2 px, square
  CHECK_FALSE(buildRenderSnapshot(*f.engine).roundPoints);
  f.engine->setPointSize(30.0f);
  CHECK(f.snap().pointSizePt == 8.0f);
  f.engine->setPointSize(0.0f);
  CHECK(f.snap().pointSizePt == 1.0f);
}

TEST_CASE("light canvas theme inverts intensity, darkens palettes and updates rows", "[color][engine]") {
  const color::Theme& dark = color::theme(CanvasTheme::Dark);
  const color::Theme& light = color::theme(CanvasTheme::Light);
  // Light background is a studio-grey gradient, brighter at the top.
  CHECK(light.background.top.r > 200);
  CHECK(light.background.top.r > light.background.bottom.r);
  // Intensity reverses on light canvas: high intensity is darkest.
  CHECK(dark.intensityRamp.front().r < dark.intensityRamp.back().r);
  CHECK(light.intensityRamp.front().r > light.intensityRamp.back().r);
  // Categorical / By Cloud colours are darker for legibility on light grey.
  for (size_t i = 0; i < color::kCategoricalSize; ++i) {
    const int darkSum = dark.categorical[i].r + dark.categorical[i].g + dark.categorical[i].b;
    const int lightSum = light.categorical[i].r + light.categorical[i].g + light.categorical[i].b;
    CHECK(lightSum < darkSum);
  }

  ViewFixture f;
  std::vector<TestPoint> points = gridCloud({0.0, 0.0, 0.0}, 4, 4, 1.0);
  for (size_t i = 0; i < points.size(); ++i) points[i].intensity = static_cast<float>(i);
  writeTestCloud(f.file("a.pcd"), points, {true, false, false});
  f.openFolder();
  const uint64_t darkRowsRev = f.snap().rowsRevision;
  const Color8 darkRowColor = f.engine->fileRows().front().color;

  f.engine->setCanvasTheme(CanvasTheme::Light);
  CHECK(f.snap().rowsRevision != darkRowsRev);
  const Color8 lightRowColor = f.engine->fileRows().front().color;
  CHECK(same(lightRowColor, color::cloudColor(f.engine->fileRows().front().id, CanvasTheme::Light)));
  CHECK_FALSE(same(darkRowColor, lightRowColor));
  CHECK(buildRenderSnapshot(*f.engine).theme == CanvasTheme::Light);

  CHECK(f.key(Key::Digit2));  // Intensity
  const UiSnapshot s = f.snap();
  REQUIRE(s.legend.mode == ColorMode::Intensity);
  REQUIRE(s.legend.ramp.size() >= 2);
  CHECK(s.legend.ramp.front().r > s.legend.ramp.back().r);
}

TEST_CASE("Eye-Dome Lighting: off by default, switched through the facade, radius in points", "[color][engine][edl]") {
  ViewFixture f;
  writeTestCloud(f.file("a.pcd"), gridCloud({0.0, 0.0, 0.0}, 4, 4, 1.0));
  f.openFolder();
  CHECK_FALSE(f.snap().eyeDomeLighting);
  CHECK_FALSE(buildRenderSnapshot(*f.engine).edl.enabled);
  const uint64_t revision = f.snap().revision;
  f.engine->setEyeDomeLighting(true);
  CHECK(f.snap().eyeDomeLighting);
  CHECK(f.snap().revision != revision);  // the menu and the Inspector follow
  const RenderSceneSnapshot frame = buildRenderSnapshot(*f.engine);
  CHECK(frame.edl.enabled);
  CHECK(frame.edl.radiusPx == Catch::Approx(kEdlRadiusPt * frame.backingScale));
  f.engine->setEyeDomeLighting(false);
  CHECK_FALSE(buildRenderSnapshot(*f.engine).edl.enabled);
}
