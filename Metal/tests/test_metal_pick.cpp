// GPU picking (SPEC 7.3, SPEC 10 picking) and the precision test through the
// whole chain: PCD file -> reader -> Engine snapshot -> Metal.

#include <catch_amalgamated.hpp>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

#include "MetalTestSupport.hpp"
#include "data/SyntheticCloud.hpp"
#include "facade/EngineImpl.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "render/PickSelection.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferencePicker.hpp"

using namespace pointloom;
using namespace pointloom::metal;
using namespace pointloom::metal::test;

namespace {

std::unique_ptr<MetalContext> contextOrSkip() {
  auto context = MetalContext::createDefault();
  if (!context) SKIP("no Metal device available");
  return context;
}

struct Scene {
  CameraState cam;
  Viewport vp;
  explicit Scene(uint32_t w = 64, uint32_t h = 64) {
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

DrawCloud upload(MetalAllocator& allocator, const Scene& scene, Vec3d origin, const std::vector<Vec3d>& world) {
  const Allocation p = allocator.allocate(world.size() * sizeof(PackedPosition), AllocationKind::Positions);
  auto* out = static_cast<PackedPosition*>(p.cpuPtr);
  for (size_t i = 0; i < world.size(); ++i) {
    const Vec3d l = world[i] - origin;
    out[i] = {static_cast<float>(l.x), static_cast<float>(l.y), static_cast<float>(l.z)};
  }
  return makeCloud(p.id, world.size(), origin, scene.cam, 0.0f, 1.0f);
}

uint32_t idAt(const PickReadback& r, uint32_t x, uint32_t y) {
  REQUIRE(x >= r.originXPx);
  REQUIRE(y >= r.originYPx);
  REQUIRE(x < r.originXPx + r.width);
  REQUIRE(y < r.originYPx + r.height);
  return r.ids[static_cast<size_t>(y - r.originYPx) * r.width + (x - r.originXPx)];
}

std::pair<uint32_t, uint32_t> pixelOf(const Scene& scene, Vec3d world) {
  const ScreenPoint s = camera::project(scene.cam, scene.vp, world);
  return {static_cast<uint32_t>(std::floor(s.x)), static_cast<uint32_t>(std::floor(s.y))};
}

PickRequest pickAt(uint32_t x, uint32_t y, uint64_t id = 7) {
  PickRequest r;
  r.pickRequestId = id;
  r.viewRequestId = 3;
  r.xPx = x;
  r.yPx = y;
  r.windowPx = 15;
  return r;
}

/// Waits for engine work through its event callback.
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
  template <class Done>
  bool pump(Engine& engine, Done done) {
    for (int i = 0; i < 200; ++i) {
      std::unique_lock<std::mutex> lock(m);
      const int seen = pending;
      lock.unlock();
      engine.processPendingEvents();
      if (done()) return true;
      lock.lock();
      cv.wait_for(lock, std::chrono::seconds(10), [&] { return pending > seen; });
    }
    return false;
  }
};

}  // namespace

TEST_CASE("a pick pass returns the global id under the target, 0 elsewhere", "[metal][pick]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene;
  const std::vector<Vec3d> points = {scene.ahead(-2.0, 1.0), scene.ahead(0.5, -1.0), scene.ahead(2.5, 2.0)};
  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
  snap.clouds = {upload(allocator, scene, scene.ahead(0.0, 0.0), points)};
  snap.clouds[0].pickIdBase = 1;
  const auto [x, y] = pixelOf(scene, points[1]);
  snap.picks = {pickAt(x, y, 7), pickAt(1, 62, 8)};
  OffscreenTarget target(*context, 64, 64);
  std::vector<PickReadback> picks;
  target.render(renderer, allocator, snap, nullptr, &picks);
  REQUIRE(picks.size() == 2);
  const PickReadback& hit = picks[0];
  CHECK_FALSE(hit.failed);
  CHECK(hit.pickRequestId == 7);
  CHECK(hit.viewRequestId == 3);
  CHECK(hit.width == 15);
  CHECK(hit.height == 15);
  CHECK(idAt(hit, x, y) == 2);  // pickIdBase 1 + index 1
  // A window at the corner is clipped to the viewport and finds nothing.
  const PickReadback& miss = picks[1];
  CHECK(miss.originXPx == 0);
  CHECK(miss.width == 9);   // x from 0 to 8
  CHECK(miss.height == 9);  // y from 55 to 63
  for (uint32_t id : miss.ids) CHECK(id == 0);
}

TEST_CASE("an automatic pick's 61 x 61 window reaches points the 15 x 15 window misses", "[metal][pick]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene;
  const std::vector<Vec3d> points = {scene.ahead(0.0, 0.0)};
  RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 3.0f);
  snap.clouds = {upload(allocator, scene, scene.ahead(0.0, 0.0), points)};
  snap.clouds[0].pickIdBase = 1;
  const auto [x, y] = pixelOf(scene, points[0]);
  REQUIRE(x >= 20);
  // The target 20 px to the left of the point: SPEC 8.7 level 2.
  PickRequest narrow = pickAt(x - 20, y, 7);
  PickRequest wide = pickAt(x - 20, y, 8);
  wide.windowPx = 61;
  PickRequest edge = pickAt(63, y, 9);  // clipped by the viewport's right edge
  edge.windowPx = 61;
  snap.picks = {narrow, wide, edge};
  OffscreenTarget target(*context, 64, 64);
  std::vector<PickReadback> picks;
  target.render(renderer, allocator, snap, nullptr, &picks);
  REQUIRE(picks.size() == 3);
  for (uint32_t id : picks[0].ids) CHECK(id == 0);
  REQUIRE(x - 20 < 30);  // the wide window starts at the viewport's left edge
  CHECK(picks[1].originXPx == 0);
  CHECK(picks[1].width == (x - 20) + 30 + 1);
  CHECK(picks[1].height == 61);
  CHECK(idAt(picks[1], x, y) == 1);
  CHECK(picks[2].originXPx == 33);
  CHECK(picks[2].width == 31);  // x from 33 to 63
  for (uint32_t id : picks[2].ids) CHECK(id == 0);  // the point is left of the window
}

TEST_CASE("each cloud owns a contiguous id range; the front-most point wins", "[metal][pick]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  Scene scene;
  const Vec3d near = scene.ahead(1.0, 0.0, 5.0), far = scene.ahead(2.0, 0.0, 10.0);  // the same direction
  DrawCloud a = upload(allocator, scene, scene.ahead(0.0, 0.0), {scene.ahead(-2.0, 0.0), scene.ahead(-1.0, 2.0), far});
  DrawCloud b = upload(allocator, scene, scene.ahead(0.0, 0.0), {scene.ahead(-2.5, -2.0), near});
  a.pickIdBase = 1;
  b.pickIdBase = 1 + 3;
  const auto [x, y] = pixelOf(scene, near);
  OffscreenTarget target(*context, 64, 64);
  for (bool nearFirst : {true, false}) {
    RenderSceneSnapshot snap = makeSnapshot(scene.cam, scene.vp, 4.0f);
    snap.clouds = nearFirst ? std::vector<DrawCloud>{b, a} : std::vector<DrawCloud>{a, b};
    snap.picks = {pickAt(x, y)};
    std::vector<PickReadback> picks;
    target.render(renderer, allocator, snap, nullptr, &picks);
    INFO("near cloud drawn first: " << nearFirst);
    CHECK(idAt(picks.at(0), x, y) == 5);  // cloud b (base 4), index 1, at 5 m beats a's point at 10 m
  }
}

TEST_CASE("the GPU pick pass matches the CPU reference", "[metal][pick]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  SyntheticCloudSpec spec;
  spec.pointCount = 20000;
  spec.length = 60.0;
  spec.width = 12.0;
  const Allocation p = allocator.allocate(spec.pointCount * sizeof(PackedPosition), AllocationKind::Positions);
  const auto stats = generateSyntheticCloud(spec, static_cast<PackedPosition*>(p.cpuPtr), nullptr);
  REQUIRE(stats);
  CameraState cam;
  Viewport vp;
  vp.widthPx = 320;
  vp.heightPx = 240;
  camera::resetOrientation(cam, stats->principalYaw, stats->robustBounds);
  camera::fitBounds(cam, vp, stats->robustBounds, PivotSource::ActiveCenter);
  OffscreenTarget target(*context, 320, 240);
  for (float size : {2.0f, 6.0f}) {
    RenderSceneSnapshot snap = makeSnapshot(cam, vp, size);
    snap.clouds = {makeCloud(p.id, spec.pointCount, stats->origin, cam, 0.0f, 1.0f)};
    snap.picks = {pickAt(160, 120, 1), pickAt(100, 140, 2), pickAt(230, 100, 3)};
    std::vector<PickReadback> gpu;
    target.render(renderer, allocator, snap, nullptr, &gpu);
    REQUIRE(gpu.size() == 3);
    const auto* positions = static_cast<const PackedPosition*>(allocator.buffer(p.id)->contents());
    size_t hits = 0, agree = 0, selectedAgree = 0, selections = 0;
    for (size_t k = 0; k < gpu.size(); ++k) {
      const PickReadback cpu =
          pointloom::test::renderPickWindow(snap, snap.picks[k], [&](AllocationId) { return positions; });
      REQUIRE(cpu.ids.size() == gpu[k].ids.size());
      for (size_t i = 0; i < cpu.ids.size(); ++i) {
        if (cpu.ids[i] == 0 && gpu[k].ids[i] == 0) continue;
        ++hits;
        agree += cpu.ids[i] == gpu[k].ids[i] ? 1 : 0;
      }
      auto depth = [&](uint32_t id) {
        const PackedPosition& l = positions[id - 1];
        const Vec3d w{stats->origin.x + l.x, stats->origin.y + l.y, stats->origin.z + l.z};
        return dot(w - cam.eyeWorld, camera::forward(cam));
      };
      const auto a = render::selectPickHit(cpu.ids, int32_t(cpu.originXPx), int32_t(cpu.originYPx), cpu.width,
                                           cpu.height, int32_t(snap.picks[k].xPx), int32_t(snap.picks[k].yPx), depth);
      const auto b = render::selectPickHit(gpu[k].ids, int32_t(gpu[k].originXPx), int32_t(gpu[k].originYPx),
                                           gpu[k].width, gpu[k].height, int32_t(snap.picks[k].xPx),
                                           int32_t(snap.picks[k].yPx), depth);
      if (a || b) {
        ++selections;
        selectedAgree += (a && b && a->id == b->id) ? 1 : 0;
      }
    }
    INFO("size " << size << ": " << agree << " of " << hits << " hit pixels agree; " << selectedAgree << " of "
                 << selections << " selections");
    CHECK(hits > 50);
    CHECK(agree >= hits * 95 / 100);
    CHECK(selectedAgree == selections);
  }
  allocator.release(p.id);
  allocator.waitForAllFrames();
}

TEST_CASE("picking through the engine and the GPU sets the pivot without moving the view", "[metal][pick][engine]") {
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  ManualClock clock;
  Waiter waiter;
  EngineConfig config;
  config.allocator = &allocator;
  config.clock = &clock;
  config.physicalMemoryBytes = 16ull << 30;
  auto engine = makeEngine(config);
  engine->setEventCallback(&Waiter::callback, &waiter);
  engine->setViewport(480, 320, 1.0f);
  engine->debugLoadSyntheticCloud(100000);
  REQUIRE(waiter.pump(*engine, [&] { return engine->snapshot().hasData && engine->snapshot().hud.status == LoadStatus::Idle; }));
  clock.advance(5.0);  // no pivot marker in the frames below
  engine->processPendingEvents();

  OffscreenTarget target(*context, 480, 320);
  const RenderSceneSnapshot before = buildRenderSnapshot(*engine);
  engine->perform(Action::PivotAtScreenCenter);  // ⇧P
  const RenderSceneSnapshot frame = buildRenderSnapshot(*engine);
  REQUIRE(frame.picks.size() == 1);
  std::vector<PickReadback> picks;
  target.render(renderer, allocator, frame, nullptr, &picks);
  REQUIRE(picks.size() == 1);
  deliverPickReadback(*engine, picks[0]);
  REQUIRE(waiter.pump(*engine, [&] { return !engineImpl(*engine).pickPending(); }));

  const UiSnapshot s = engine->snapshot();
  CHECK(s.hud.toast.kind == ToastKind::PivotSet);
  CHECK(s.hud.pivotSource == PivotSource::ScreenCenter);
  const CameraState& cam = engineImpl(*engine).camera();
  const ScreenPoint p = camera::project(cam, engineImpl(*engine).viewport(), cam.pivotWorld);
  CHECK(std::fabs(p.x - 240.0) <= 8.0);  // within the 15 x 15 window
  CHECK(std::fabs(p.y - 160.0) <= 8.0);
  clock.advance(5.0);
  engine->processPendingEvents();
  const RenderSceneSnapshot after = buildRenderSnapshot(*engine);
  for (int i = 0; i < 16; ++i) {
    CHECK(after.viewRotation.m[i] == before.viewRotation.m[i]);
    CHECK(after.projection.m[i] == before.projection.m[i]);
  }
  for (int k = 0; k < 3; ++k) CHECK(after.clouds.at(0).originRel[k] == before.clouds.at(0).originRel[k]);

  engine->setEventCallback(nullptr, nullptr);
  engine->shutdown();
  allocator.waitForAllFrames();
  REQUIRE(allocator.liveBytes() == 0);
}

TEST_CASE("precision through the whole chain: PCD at 0, 1e6 and 1e7 renders the same", "[metal][render][precision]") {
  // SPEC 10: the same shape at three offsets, camera at the same relative
  // pose. Unlike the backend-only test, this one goes through the reader
  // (origin, float32 local coordinates) and the Engine's snapshot.
  auto context = contextOrSkip();
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  constexpr uint32_t kW = 320, kH = 240;
  OffscreenTarget target(*context, kW, kH);
  pointloom::test::TempDir dir;
  const Vec3d centers[] = {{0.0, 0.0, 50.0}, {1e6, 1e6, 50.0}, {1e7, 1e7, 50.0}};
  std::vector<Image> images;
  for (size_t k = 0; k < 3; ++k) {
    SyntheticCloudSpec shape;
    shape.pointCount = 20000;
    shape.center = centers[k];
    shape.length = 40.0;
    shape.width = 8.0;
    pointloom::test::PcdSpec spec;
    spec.width = shape.pointCount;
    spec.fields = {{"x", 'F', 8, 1}, {"y", 'F', 8, 1}, {"z", 'F', 8, 1}};
    const auto path = dir.file("shape" + std::to_string(k) + ".pcd");
    pointloom::test::writePcd(path, spec, [&](uint64_t i, size_t f, uint32_t) {
      const Vec3d w = syntheticPoint(shape, i);
      return f == 0 ? w.x : (f == 1 ? w.y : w.z);
    });

    ManualClock clock;
    Waiter waiter;
    EngineConfig config;
    config.allocator = &allocator;
    config.clock = &clock;
    config.physicalMemoryBytes = 16ull << 30;
    auto engine = makeEngine(config);
    engine->setEventCallback(&Waiter::callback, &waiter);
    engine->setViewport(kW, kH, 1.0f);
    REQUIRE(engine->openFile(path.c_str()) == OpenResult::Opened);
    REQUIRE(waiter.pump(*engine, [&] { return engine->snapshot().hasData && engine->snapshot().hud.status == LoadStatus::Idle; }));
    CameraState& cam = engineImpl(*engine).mutableCamera();
    cam.eyeWorld = centers[k] + Vec3d{-30.0, -25.0, 40.0};
    cam.yaw = degToRad(40.0);
    cam.pitch = degToRad(-35.0);
    clock.advance(5.0);  // no pivot marker
    engine->processPendingEvents();
    const RenderSceneSnapshot snap = buildRenderSnapshot(*engine);
    REQUIRE(snap.clouds.size() == 1);
    Image image;
    target.render(renderer, allocator, snap, &image);
    images.push_back(std::move(image));
    engine->setEventCallback(nullptr, nullptr);
    engine->shutdown();
    allocator.waitForAllFrames();
  }
  const size_t fg = countForeground(images[0], renderer.background);
  REQUIRE(fg > kW * kH / 20);
  for (size_t k = 1; k < images.size(); ++k) {
    size_t differing = 0;
    for (size_t i = 0; i + 3 < images[0].bgra.size(); i += 4) {
      int maxDelta = 0;
      for (size_t c = 0; c < 3; ++c) maxDelta = std::max(maxDelta, std::abs(images[0].bgra[i + c] - images[k].bgra[i + c]));
      if (maxDelta > 8) ++differing;
    }
    INFO("offset " << k << ": " << differing << " differing of " << fg << " foreground pixels");
    CHECK(differing <= fg / 200);  // <= 0.5 %
  }
  REQUIRE(allocator.liveBytes() == 0);
}
