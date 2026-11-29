// Metal backend tests. They need a Metal device and SKIP when there is none.

#include <catch_amalgamated.hpp>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <mutex>

#include "MetalTestSupport.hpp"
#include "ShaderTypes.hpp"
#include "data/SyntheticCloud.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/data/Stats.hpp"

using namespace pointloom;
using namespace pointloom::metal;
using namespace pointloom::metal::test;

namespace {

std::unique_ptr<MetalContext> contextOrSkip() {
  auto context = MetalContext::createDefault();
  if (!context) SKIP("no Metal device available");
  return context;
}

struct RecordingSink final : BackendEventSink {
  std::vector<AllocationId> published;
  std::vector<AllocationId> released;
  void allocationPublished(AllocationId id) noexcept override { published.push_back(id); }
  void allocationReleased(AllocationId id, size_t) noexcept override { released.push_back(id); }
};

/// Uploads a synthetic cloud into a Metal allocation; returns its stats.
CloudStats uploadSynthetic(MetalAllocator& allocator, const SyntheticCloudSpec& spec, AllocationId* id) {
  const Allocation a = allocator.allocate(spec.pointCount * sizeof(PackedPosition), AllocationKind::Positions);
  auto stats = generateSyntheticCloud(spec, static_cast<PackedPosition*>(a.cpuPtr), nullptr);
  REQUIRE(stats);
  *id = a.id;
  return *stats;
}

/// Same shape, but stored the naive way: float32 world coordinates, origin 0.
AllocationId uploadFloatWorld(MetalAllocator& allocator, const SyntheticCloudSpec& spec) {
  const Allocation a = allocator.allocate(spec.pointCount * sizeof(PackedPosition), AllocationKind::Positions);
  auto* out = static_cast<PackedPosition*>(a.cpuPtr);
  for (uint64_t i = 0; i < spec.pointCount; ++i) {
    const Vec3d w = syntheticPoint(spec, i);
    out[i] = PackedPosition{static_cast<float>(w.x), static_cast<float>(w.y), static_cast<float>(w.z)};
  }
  return a.id;
}

void writePpm(const Image& image, const std::string& path) {
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << image.width << " " << image.height << "\n255\n";
  for (size_t i = 0; i + 3 < image.bgra.size(); i += 4) {
    const char rgb[3] = {static_cast<char>(image.bgra[i + 2]), static_cast<char>(image.bgra[i + 1]),
                         static_cast<char>(image.bgra[i])};
    out.write(rgb, 3);
  }
}

struct Diff {
  size_t foreground = 0;
  size_t differing = 0;
};

Diff compareImages(const Image& a, const Image& b, const Background& bg) {
  Diff d;
  d.foreground = std::max(countForeground(a, bg), countForeground(b, bg));
  for (size_t i = 0; i + 3 < a.bgra.size(); i += 4) {
    int maxDelta = 0;
    for (size_t c = 0; c < 3; ++c) maxDelta = std::max(maxDelta, std::abs(a.bgra[i + c] - b.bgra[i + c]));
    if (maxDelta > 8) ++d.differing;
  }
  return d;
}

}  // namespace

TEST_CASE("Metal uniform layout matches the documented GPU contract", "[metal][layout]") {
  STATIC_REQUIRE(sizeof(FrameUniforms) == 144);
  STATIC_REQUIRE(sizeof(CloudUniforms) == 64);
  STATIC_REQUIRE(sizeof(OverlayLineGpu) == 48);
  STATIC_REQUIRE(sizeof(BackgroundUniforms) == 48);
  STATIC_REQUIRE(kPaletteEntries == 832);
  STATIC_REQUIRE(sizeof(PackedPosition) == 12);
  STATIC_REQUIRE(sizeof(Rgba8) == 4);
}

TEST_CASE("Metal allocator hands out shared buffers and publishes immediately", "[metal][allocator]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  RecordingSink sink;
  allocator.setEventSink(&sink);
  const Allocation a = allocator.allocate(1200, AllocationKind::Positions);
  REQUIRE(a.id != 0);
  REQUIRE(a.cpuPtr != nullptr);
  REQUIRE(allocator.buffer(a.id) != nullptr);
  REQUIRE(allocator.buffer(a.id)->contents() == a.cpuPtr);
  // Decoders read these buffers back (ADR-021): shared and CPU-cached, not write-combined.
  REQUIRE(allocator.buffer(a.id)->storageMode() == MTL::StorageModeShared);
  REQUIRE(allocator.buffer(a.id)->cpuCacheMode() == MTL::CPUCacheModeDefaultCache);
  REQUIRE(allocator.liveBytes() == 1200);
  allocator.publish(a.id);
  REQUIRE(sink.published == std::vector<AllocationId>{a.id});
  allocator.release(a.id);  // no frame in flight: freed at once
  REQUIRE(sink.released == std::vector<AllocationId>{a.id});
  REQUIRE(allocator.buffer(a.id) == nullptr);
  REQUIRE(allocator.liveBytes() == 0);
  allocator.setEventSink(nullptr);
}

TEST_CASE("Metal allocator defers release until in-flight frames complete", "[metal][allocator]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  RecordingSink sink;
  allocator.setEventSink(&sink);
  const Allocation a = allocator.allocate(64, AllocationKind::Positions);
  allocator.publish(a.id);
  const uint64_t frame1 = allocator.beginFrame();  // frame 1 may read the buffer
  allocator.release(a.id);
  REQUIRE(allocator.buffer(a.id) == nullptr);  // no longer usable for new frames
  REQUIRE(allocator.pendingReleaseCount() == 1);
  REQUIRE(sink.released.empty());
  allocator.frameCompleted(frame1);
  REQUIRE(allocator.pendingReleaseCount() == 0);
  REQUIRE(sink.released == std::vector<AllocationId>{a.id});

  // Frames begun after the release do not hold it back.
  const Allocation b = allocator.allocate(64, AllocationKind::Positions);
  allocator.publish(b.id);
  const uint64_t frame2 = allocator.beginFrame();
  allocator.release(b.id);
  const uint64_t frame3 = allocator.beginFrame();
  allocator.frameCompleted(frame2);
  REQUIRE(allocator.pendingReleaseCount() == 0);
  allocator.frameCompleted(frame3);
  allocator.waitForAllFrames();
  allocator.setEventSink(nullptr);
}

TEST_CASE("Metal allocator frees a buffer that was never published at once", "[metal][allocator]") {
  // A cancelled load, or buffers replaced by right-sized ones before
  // publishing (ADR-021): no frame can have used them (SPEC 8.4).
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  RecordingSink sink;
  allocator.setEventSink(&sink);
  const Allocation a = allocator.allocate(64, AllocationKind::Positions);
  const uint64_t frame = allocator.beginFrame();
  allocator.release(a.id);
  REQUIRE(allocator.pendingReleaseCount() == 0);
  REQUIRE(sink.released == std::vector<AllocationId>{a.id});
  REQUIRE(allocator.liveBytes() == 0);
  allocator.frameCompleted(frame);
  allocator.setEventSink(nullptr);
}

TEST_CASE("the engine's UTM-scale synthetic cloud renders through Metal", "[metal][render]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());

  struct Waiter {
    std::mutex m;
    std::condition_variable cv;
    int pending = 0;
    static void callback(void* ctx, EventKind kind) {
      auto* self = static_cast<Waiter*>(ctx);
      std::lock_guard<std::mutex> lock(self->m);
      if (kind == EventKind::PendingWork) ++self->pending;
      self->cv.notify_all();
    }
  } waiter;

  EngineConfig config;
  config.allocator = &allocator;
  config.physicalMemoryBytes = 16ull << 30;
  auto engine = makeEngine(config);
  engine->setEventCallback(&Waiter::callback, &waiter);
  engine->setViewport(480, 320, 1.0f);
  engine->debugLoadSyntheticCloud(100000);
  for (int i = 0; i < 100 && !engine->snapshot().hasData; ++i) {
    std::unique_lock<std::mutex> lock(waiter.m);
    const int seen = waiter.pending;
    lock.unlock();
    engine->processPendingEvents();
    if (engine->snapshot().hasData) break;
    lock.lock();
    waiter.cv.wait_for(lock, std::chrono::seconds(10), [&] { return waiter.pending > seen; });
  }
  REQUIRE(engine->snapshot().hasData);
  REQUIRE(engine->snapshot().inspector.origin.y > 3e6);  // really at UTM scale

  const RenderSceneSnapshot snap = buildRenderSnapshot(*engine);
  REQUIRE(snap.clouds.size() == 1);
  OffscreenTarget target(*context, 480, 320);
  Image image;
  target.render(renderer, allocator, snap, &image);
  if (const char* dump = std::getenv("POINTLOOM_DUMP_DIR")) writePpm(image, std::string(dump) + "/synthetic.ppm");
  const size_t fg = countForeground(image, renderer.background);
  INFO("foreground pixels: " << fg);
  REQUIRE(fg > 480 * 320 / 100);  // a thin 600 x 60 m corridor framed by its bounding sphere
  // Reset View frames the robust centre: points around the image centre.
  size_t centre = 0;
  for (uint32_t y = 120; y < 200; ++y)
    for (uint32_t x = 180; x < 300; ++x) centre += isForeground(image, x, y, renderer.background) ? 1 : 0;
  REQUIRE(centre > 100);

  engine->setEventCallback(nullptr, nullptr);
  engine->shutdown();
  allocator.waitForAllFrames();
  REQUIRE(allocator.liveBytes() == 0);
}

TEST_CASE("reverse-Z keeps the nearest point regardless of draw order", "[metal][render][depth]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());

  CameraState cam;
  cam.eyeWorld = {500000.0, 3500000.0, 50.0};
  cam.yaw = degToRad(90.0);  // looking along +Y
  cam.pitch = 0.0;
  Viewport vp;
  vp.widthPx = 64;
  vp.heightPx = 64;

  // Two single-point clouds straight ahead at 5 m and 20 m. Their height ranges
  // are chosen so the near one is red (top of ramp) and the far one blue.
  auto onePoint = [&](double distance) {
    const Allocation a = allocator.allocate(sizeof(PackedPosition), AllocationKind::Positions);
    *static_cast<PackedPosition*>(a.cpuPtr) = PackedPosition{0.0f, 0.0f, 0.0f};
    return std::make_pair(a.id, cam.eyeWorld + Vec3d{0.0, distance, 0.0});
  };
  const auto [nearId, nearOrigin] = onePoint(5.0);
  const auto [farId, farOrigin] = onePoint(20.0);
  const DrawCloud nearCloud = makeCloud(nearId, 1, nearOrigin, cam, -1.0f, 0.0f);  // t = 1 -> red
  const DrawCloud farCloud = makeCloud(farId, 1, farOrigin, cam, 0.0f, 1.0f);      // t = 0 -> blue

  OffscreenTarget target(*context, 64, 64);
  for (bool farLast : {true, false}) {
    RenderSceneSnapshot snap = makeSnapshot(cam, vp, 8.0f);
    if (farLast) {
      snap.clouds = {nearCloud, farCloud};
    } else {
      snap.clouds = {farCloud, nearCloud};
    }
    Image image;
    target.render(renderer, allocator, snap, &image);
    const auto px = image.at(32, 32);  // B, G, R, A
    INFO("far drawn last: " << farLast << " pixel BGR " << int(px[0]) << "," << int(px[1]) << "," << int(px[2]));
    REQUIRE(px[2] > 150);  // the red end of the ramp: the near point wins
    REQUIRE(px[0] < 80);
  }
}

TEST_CASE("dimmed clouds are drawn at reduced brightness", "[metal][render]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  CameraState cam;
  cam.eyeWorld = {0.0, 0.0, 0.0};
  cam.yaw = degToRad(90.0);
  cam.pitch = 0.0;
  Viewport vp;
  vp.widthPx = 32;
  vp.heightPx = 32;
  const Allocation a = allocator.allocate(sizeof(PackedPosition), AllocationKind::Positions);
  *static_cast<PackedPosition*>(a.cpuPtr) = PackedPosition{0.0f, 0.0f, 0.0f};
  DrawCloud cloud = makeCloud(a.id, 1, {0.0, 10.0, 0.0}, cam, -1.0f, 0.0f);
  OffscreenTarget target(*context, 32, 32);

  RenderSceneSnapshot snap = makeSnapshot(cam, vp, 6.0f);
  snap.clouds = {cloud};
  Image bright, dim;
  target.render(renderer, allocator, snap, &bright);
  snap.clouds[0].dimmed = true;
  target.render(renderer, allocator, snap, &dim);
  const int r1 = bright.at(16, 16)[2], r2 = dim.at(16, 16)[2];
  REQUIRE(r2 == Catch::Approx(r1 * kDimBrightness).margin(3));
}

TEST_CASE("precision: the same shape renders identically at 0, 1e6 and 1e7", "[metal][render][precision]") {
  // SPEC 10: same synthetic shape at three offsets, camera at the same relative
  // pose; the offscreen images must match. A control that stores world
  // coordinates as float32 must visibly break at 1e7 so nobody "simplifies"
  // the coordinate chain back to that.
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  constexpr uint32_t kW = 320, kH = 240;
  OffscreenTarget target(*context, kW, kH);
  Viewport vp;
  vp.widthPx = kW;
  vp.heightPx = kH;

  auto specAt = [](Vec3d center) {
    SyntheticCloudSpec spec;
    spec.pointCount = 20000;
    spec.center = center;
    spec.length = 40.0;
    spec.width = 8.0;
    return spec;
  };
  auto cameraAt = [](Vec3d center) {
    CameraState cam;
    cam.eyeWorld = center + Vec3d{-30.0, -25.0, 40.0};
    cam.yaw = degToRad(40.0);
    cam.pitch = degToRad(-35.0);
    return cam;
  };

  const Vec3d centers[] = {{0.0, 0.0, 50.0}, {1e6, 1e6, 50.0}, {1e7, 1e7, 50.0}};
  std::vector<Image> images;
  for (const Vec3d& c : centers) {
    const SyntheticCloudSpec spec = specAt(c);
    AllocationId id = 0;
    const CloudStats stats = uploadSynthetic(allocator, spec, &id);
    const CameraState cam = cameraAt(c);
    RenderSceneSnapshot snap = makeSnapshot(cam, vp, 2.0f);
    snap.clouds = {makeCloud(id, spec.pointCount, stats.origin, cam,
                             static_cast<float>(stats.robustBounds.min.z - stats.origin.z),
                             static_cast<float>(stats.robustBounds.max.z - stats.origin.z))};
    Image image;
    target.render(renderer, allocator, snap, &image);
    images.push_back(std::move(image));
    allocator.release(id);
  }

  const size_t fg = countForeground(images[0], renderer.background);
  REQUIRE(fg > kW * kH / 20);
  for (size_t k = 1; k < images.size(); ++k) {
    const Diff d = compareImages(images[0], images[k], renderer.background);
    INFO("offset " << k << ": " << d.differing << " differing of " << d.foreground << " foreground pixels");
    REQUIRE(d.differing <= d.foreground / 200);  // <= 0.5 %
  }

  // Control: float32 world coordinates at 1e7.
  {
    const Vec3d c = centers[2];
    const SyntheticCloudSpec spec = specAt(c);
    AllocationId reference = 0;
    const CloudStats stats = uploadSynthetic(allocator, spec, &reference);  // for the height range
    allocator.release(reference);
    const AllocationId naive = uploadFloatWorld(allocator, spec);
    const CameraState cam = cameraAt(c);
    RenderSceneSnapshot snap = makeSnapshot(cam, vp, 2.0f);
    snap.clouds = {makeCloud(naive, spec.pointCount, Vec3d{0.0, 0.0, 0.0}, cam,
                             static_cast<float>(stats.robustBounds.min.z),
                             static_cast<float>(stats.robustBounds.max.z))};
    Image image;
    target.render(renderer, allocator, snap, &image);
    const Diff d = compareImages(images[0], image, renderer.background);
    INFO("float-world control: " << d.differing << " differing of " << d.foreground << " foreground pixels");
    REQUIRE(d.differing > d.foreground / 5);  // clearly wrong
    allocator.release(naive);
  }
  allocator.waitForAllFrames();
  REQUIRE(allocator.liveBytes() == 0);
}
