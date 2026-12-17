// GPU layout and colour (SPEC 7.4, SPEC 10 "布局与颜色"): known points land on
// the expected pixels, colours come back unchanged (no double sRGB
// conversion), every colour mode reads the right attribute, square and round
// points, the background gradient and the overlay lines.

#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstring>
#include <vector>

#include "MetalTestSupport.hpp"
#include "ShaderTypes.hpp"
#include "pointloom/render/ColorTables.hpp"

using namespace pointloom;
using namespace pointloom::metal;
using namespace pointloom::metal::test;

namespace {

std::unique_ptr<MetalContext> contextOrSkip() {
  auto context = MetalContext::createDefault();
  if (!context) SKIP("no Metal device available");
  return context;
}

/// A camera looking along +Y at UTM scale; points 10 m ahead.
struct Scene {
  CameraState cam;
  Viewport vp;
  Scene(uint32_t w = 64, uint32_t h = 64) {
    cam.eyeWorld = {500000.0, 3500000.0, 50.0};
    cam.yaw = degToRad(90.0);
    cam.pitch = 0.0;
    vp.widthPx = w;
    vp.heightPx = h;
  }
  Vec3d ahead(double right, double up, double distance = 10.0) const {
    return cam.eyeWorld + camera::forward(cam) * distance + camera::right(cam) * right + camera::up(cam) * up;
  }
};

struct Attributes {
  std::vector<float> intensity;
  std::vector<Rgba8> rgba;
  std::vector<uint32_t> label;
};

/// One cloud with its origin at `origin` and the given local points.
DrawCloud uploadCloud(MetalAllocator& allocator, const Scene& scene, Vec3d origin,
                      const std::vector<PackedPosition>& local, const Attributes& attributes = {}) {
  const Allocation p = allocator.allocate(local.size() * sizeof(PackedPosition), AllocationKind::Positions);
  std::memcpy(p.cpuPtr, local.data(), local.size() * sizeof(PackedPosition));
  DrawCloud cloud = makeCloud(p.id, local.size(), origin, scene.cam, 0.0f, 1.0f);
  if (!attributes.intensity.empty()) {
    const Allocation a = allocator.allocate(attributes.intensity.size() * 4, AllocationKind::Intensity);
    std::memcpy(a.cpuPtr, attributes.intensity.data(), attributes.intensity.size() * 4);
    cloud.intensity = a.id;
  }
  if (!attributes.rgba.empty()) {
    const Allocation a = allocator.allocate(attributes.rgba.size() * 4, AllocationKind::Rgba);
    std::memcpy(a.cpuPtr, attributes.rgba.data(), attributes.rgba.size() * 4);
    cloud.rgba = a.id;
  }
  if (!attributes.label.empty()) {
    const Allocation a = allocator.allocate(attributes.label.size() * 4, AllocationKind::Label);
    std::memcpy(a.cpuPtr, attributes.label.data(), attributes.label.size() * 4);
    cloud.label = a.id;
  }
  return cloud;
}

/// Screen pixel of a world point (double math).
std::pair<uint32_t, uint32_t> pixelOf(const Scene& scene, Vec3d world) {
  const ScreenPoint s = camera::project(scene.cam, scene.vp, world);
  return {static_cast<uint32_t>(std::floor(s.x)), static_cast<uint32_t>(std::floor(s.y))};
}

void requireColor(const Image& image, uint32_t x, uint32_t y, Color8 expected, int tolerance = 1) {
  const auto px = image.at(x, y);  // B, G, R, A
  INFO("pixel (" << x << ", " << y << ") RGB " << int(px[2]) << "," << int(px[1]) << "," << int(px[0]) << " expected "
                 << int(expected.r) << "," << int(expected.g) << "," << int(expected.b));
  REQUIRE(std::abs(px[2] - expected.r) <= tolerance);
  REQUIRE(std::abs(px[1] - expected.g) <= tolerance);
  REQUIRE(std::abs(px[0] - expected.b) <= tolerance);
}

}  // namespace

TEST_CASE("positions land on the projected pixels (12-byte stride)", "[metal][layout]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(96, 64);
  // Three points relative to an origin 1 m right of the view line; with a
  // 12-byte stride every point lands where the CPU projects it.
  const Vec3d origin = scene.ahead(1.0, 0.0);
  const std::vector<Vec3d> world = {scene.ahead(-2.0, 1.0), scene.ahead(0.5, -1.5), scene.ahead(3.0, 2.0)};
  std::vector<PackedPosition> local;
  for (const Vec3d& w : world) {
    const Vec3d l = w - origin;
    local.push_back({static_cast<float>(l.x), static_cast<float>(l.y), static_cast<float>(l.z)});
  }
  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
  snap.clouds = {uploadCloud(allocator, scene, origin, local)};
  OffscreenTarget target(*context, 96, 64);
  Image image;
  target.render(renderer, allocator, snap, &image);
  size_t lit = 0;
  for (const Vec3d& w : world) {
    const auto [x, y] = pixelOf(scene, w);
    REQUIRE(isForeground(image, x, y, renderer.background));
    lit += 9;
  }
  CHECK(countForeground(image, renderer.background) == lit);  // three 3 x 3 squares, nothing else
}

TEST_CASE("colour modes read the right attribute and colours come back unchanged", "[metal][color]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(64, 32);
  // Two points side by side, 3 px squares.
  const Vec3d origin = scene.ahead(0.0, 0.0);
  const Vec3d a = scene.ahead(-1.5, 0.0), b = scene.ahead(1.5, 0.0);
  const std::vector<PackedPosition> local = {
      {static_cast<float>((a - origin).x), static_cast<float>((a - origin).y), static_cast<float>((a - origin).z)},
      {static_cast<float>((b - origin).x), static_cast<float>((b - origin).y), static_cast<float>((b - origin).z)}};
  Attributes attributes;
  attributes.intensity = {10.0f, 110.0f};
  attributes.rgba = {Rgba8{200, 100, 50, 255}, Rgba8{7, 250, 128, 0}};  // alpha is ignored
  attributes.label = {14, 70000};
  DrawCloud cloud = uploadCloud(allocator, scene, origin, local, attributes);
  const auto [ax, ay] = pixelOf(scene, a);
  const auto [bx, by] = pixelOf(scene, b);
  OffscreenTarget target(*context, 64, 32);

  auto render = [&](DrawCloud c, LabelPalette palette = LabelPalette::Categorical) {
    RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
    snap.labelPalette = palette;
    snap.clouds = {c};
    Image image;
    target.render(renderer, allocator, snap, &image);
    return image;
  };

  SECTION("RGB: sRGB values in, the same values out") {
    cloud.colorMode = ColorMode::Rgb;
    const Image image = render(cloud);
    requireColor(image, ax, ay, {200, 100, 50}, 0);
    requireColor(image, bx, by, {7, 250, 128}, 0);
  }
  SECTION("Intensity: stretched between the shared ends onto the grey ramp") {
    cloud.colorMode = ColorMode::Intensity;
    cloud.intensityLow = 10.0f;
    cloud.intensityHigh = 110.0f;
    const Image image = render(cloud);
    requireColor(image, ax, ay, color::intensityRamp().front());
    requireColor(image, bx, by, color::intensityRamp().back());
    cloud.intensityLow = -90.0f;  // 10 is now the middle
    requireColor(render(cloud), ax, ay, color::sampleRamp(color::intensityRamp(), 0.5));
  }
  SECTION("Label: the categorical palette and the ASPRS preset") {
    cloud.colorMode = ColorMode::Label;
    Image image = render(cloud, LabelPalette::Categorical);
    requireColor(image, ax, ay, color::labelColor(LabelPalette::Categorical, 14), 0);
    requireColor(image, bx, by, color::labelColor(LabelPalette::Categorical, 70000), 0);
    image = render(cloud, LabelPalette::Asprs);
    requireColor(image, ax, ay, color::labelColor(LabelPalette::Asprs, 14), 0);   // conductor
    requireColor(image, bx, by, color::labelColor(LabelPalette::Asprs, 70000), 0);  // beyond 255: categorical
  }
  SECTION("Height: the ramp ends at the shared range ends") {
    cloud.colorMode = ColorMode::Height;
    // Both points have local z = 0: put them at either end of the range.
    cloud.heightLowLocal = 0.0f;
    cloud.heightHighLocal = 4.0f;
    requireColor(render(cloud), ax, ay, color::heightRamp().front());
    cloud.heightLowLocal = -4.0f;
    cloud.heightHighLocal = 0.0f;
    requireColor(render(cloud), ax, ay, color::heightRamp().back());
  }
  SECTION("By Cloud: one solid colour; dimming scales every mode") {
    cloud.colorMode = ColorMode::ByCloud;
    cloud.solidColor = {30, 160, 220};
    requireColor(render(cloud), bx, by, {30, 160, 220}, 0);
    cloud.dimmed = true;
    requireColor(render(cloud), bx, by,
                 {static_cast<uint8_t>(std::lround(30 * kDimBrightness)), static_cast<uint8_t>(std::lround(160 * kDimBrightness)),
                  static_cast<uint8_t>(std::lround(220 * kDimBrightness))});
  }
}

TEST_CASE("small points are square, larger ones round", "[metal][points]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(32, 32);
  const Vec3d origin = scene.ahead(0.0, 0.0);
  DrawCloud cloud = uploadCloud(allocator, scene, origin, {{0.0f, 0.0f, 0.0f}});
  OffscreenTarget target(*context, 32, 32);
  for (float size : {3.0f, 8.0f}) {
    RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, size);
    REQUIRE(snap.roundPoints == (size > kRoundPointMinPx));
    snap.clouds = {cloud};
    Image image;
    target.render(renderer, allocator, snap, &image);
    const size_t lit = countForeground(image, renderer.background);
    INFO("size " << size << " lit " << lit);
    if (size == 3.0f) {
      CHECK(lit == 9);  // a full 3 x 3 square
    } else {
      CHECK(lit < 64);       // corners cut off
      CHECK(lit >= 44);      // ~ pi * 4^2 = 50
      CHECK_FALSE(isForeground(image, 12, 12, renderer.background));  // the sprite's corner
      CHECK(isForeground(image, 16, 16, renderer.background));
    }
  }
}

TEST_CASE("the background is a vertical gradient and overlay lines are drawn on top", "[metal][overlay]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(64, 64);
  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 2.0f);
  OverlayLine line;
  line.x0 = 8.0f;
  line.y0 = 40.5f;
  line.x1 = 56.0f;
  line.y1 = 40.5f;
  line.widthPx = 3.0f;
  line.color = {255, 0, 0};
  line.alpha = 1.0f;
  snap.overlay = {line};
  OffscreenTarget target(*context, 64, 64);
  Image image;
  target.render(renderer, allocator, snap, &image);
  // Top and bottom rows follow the gradient (#1C1F26 to #0E1014).
  requireColor(image, 2, 0, {0x1C, 0x1F, 0x26}, 1);
  requireColor(image, 2, 63, {0x0E, 0x10, 0x14}, 1);
  // The line covers its centre row fully, in its colour.
  for (uint32_t x = 10; x < 54; x += 7) requireColor(image, x, 40, {255, 0, 0}, 1);
  CHECK_FALSE(isForeground(image, 30, 30, renderer.background));  // away from the line
  // A panel can move the same local geometry without moving the gradient.
  OffscreenTarget window(*context, 128, 96);
  window.render(renderer, allocator, snap, &image, nullptr, 42, 20);
  requireColor(image, 72, 60, {255, 0, 0}, 1);
  CHECK_FALSE(isForeground(image, 30, 40, renderer.background));
  CHECK_FALSE(isForeground(image, 110, 60, renderer.background));
  CHECK_FALSE(isForeground(image, 72, 82, renderer.background));
  CHECK(image.at(2, 60) == image.at(110, 60));
  // Half transparent: blended with the background.
  snap.overlay[0].alpha = 0.5f;
  target.render(renderer, allocator, snap, &image);
  const BackgroundColor bg = renderer.background.at(40, 64);
  requireColor(image, 30, 40,
               {static_cast<uint8_t>(std::lround((1.0 + bg.r) * 0.5 * 255.0)),
                static_cast<uint8_t>(std::lround(bg.g * 0.5 * 255.0)), static_cast<uint8_t>(std::lround(bg.b * 0.5 * 255.0))},
               2);
}

TEST_CASE("light canvas theme draws light gradient and light palette", "[metal][color]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(64, 32);
  const Vec3d origin = scene.ahead(0.0, 0.0);
  const Vec3d a = scene.ahead(-1.5, 0.0), b = scene.ahead(1.5, 0.0);
  const std::vector<PackedPosition> local = {
      {static_cast<float>((a - origin).x), static_cast<float>((a - origin).y), static_cast<float>((a - origin).z)},
      {static_cast<float>((b - origin).x), static_cast<float>((b - origin).y), static_cast<float>((b - origin).z)}};
  Attributes attributes;
  attributes.intensity = {10.0f, 110.0f};
  DrawCloud cloud = uploadCloud(allocator, scene, origin, local, attributes);
  cloud.colorMode = ColorMode::Intensity;
  cloud.intensityLow = 10.0f;
  cloud.intensityHigh = 110.0f;
  const auto [ax, ay] = pixelOf(scene, a);
  const auto [bx, by] = pixelOf(scene, b);
  OffscreenTarget target(*context, 64, 32);

  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
  snap.theme = CanvasTheme::Light;
  snap.clouds = {cloud};
  Image image;
  target.render(renderer, allocator, snap, &image);

  // Studio-grey light background: visibly brighter at top-centre than bottom-corner.
  CHECK(image.at(32, 0)[0] > 205);
  CHECK(image.at(32, 0)[0] > image.at(0, 0)[0]);
  CHECK(image.at(32, 0)[0] > image.at(32, 31)[0]);
  requireColor(image, ax, ay, color::intensityRamp(CanvasTheme::Light).front());
  requireColor(image, bx, by, color::intensityRamp(CanvasTheme::Light).back());
  CHECK(image.at(ax, ay)[0] > image.at(bx, by)[0]);
}

TEST_CASE("coincident points: later clouds win depth ties, the first cloud keeps its order", "[metal][depth]") {
  // SPEC 8.6: the first (densest) cloud tests with "greater", later clouds
  // with "greater-equal", so a sparse cloud extracted from a dense one stays
  // visible where both have the same coordinates.
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene(32, 32);
  const Vec3d origin = scene.ahead(0.0, 0.0);
  const std::vector<PackedPosition> twice = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
  const auto [x, y] = pixelOf(scene, origin);
  OffscreenTarget target(*context, 32, 32);
  Image image;

  // One cloud: of two points at the same place, the first one drawn stays.
  Attributes colours;
  colours.rgba = {Rgba8{255, 0, 0, 255}, Rgba8{0, 255, 0, 255}};
  DrawCloud single = uploadCloud(allocator, scene, origin, twice, colours);
  single.colorMode = ColorMode::Rgb;
  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
  snap.clouds = {single};
  target.render(renderer, allocator, snap, &image);
  requireColor(image, x, y, {255, 0, 0});

  // Two clouds at the same place: the later one shows, in either order.
  DrawCloud dense = uploadCloud(allocator, scene, origin, {twice[0]});
  dense.colorMode = ColorMode::ByCloud;
  dense.solidColor = {255, 0, 0};
  DrawCloud sparse = uploadCloud(allocator, scene, origin, {twice[0]});
  sparse.colorMode = ColorMode::ByCloud;
  sparse.solidColor = {0, 0, 255};
  snap.clouds = {dense, sparse};
  target.render(renderer, allocator, snap, &image);
  requireColor(image, x, y, {0, 0, 255});
  snap.clouds = {sparse, dense};
  target.render(renderer, allocator, snap, &image);
  requireColor(image, x, y, {255, 0, 0});
}
