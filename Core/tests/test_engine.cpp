// Engine (Facade) behaviour: loading through the event queue, versioning,
// timers via nextDeadline(), input release, error handling and shutdown.

#include <catch_amalgamated.hpp>
#include <new>
#include <thread>

#include "EngineTestSupport.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

TEST_CASE("a synthetic cloud is generated off-thread, published and framed", "[engine]") {
  EngineFixture f;
  const UiSnapshot empty = f.engine->snapshot();
  REQUIRE_FALSE(empty.hasData);

  const uint64_t viewRequestBefore = f.impl().viewRequestId();
  f.engine->debugLoadSyntheticCloud(20000);
  REQUIRE(f.impl().viewRequestId() == viewRequestBefore + 1);
  REQUIRE(f.engine->snapshot().hud.status == LoadStatus::Loading);

  REQUIRE(f.pumpUntil([&] { return f.engine->snapshot().hasData; }));
  const UiSnapshot s = f.engine->snapshot();
  REQUIRE(s.revision > empty.revision);
  REQUIRE(s.hud.loadedPointCount == 20000);
  REQUIRE(s.hud.status == LoadStatus::Idle);
  // First cloud: Reset View -> pivot at the robust centre (ActiveCenter).
  REQUIRE(s.hud.pivotSource == PivotSource::ActiveCenter);
  const Vec3d c = (s.inspector.robustBoundsMin + s.inspector.robustBoundsMax) * 0.5;
  REQUIRE(s.hud.pivotWorld.x == Approx(c.x));
  REQUIRE(s.hud.pivotWorld.y == Approx(c.y));
  REQUIRE(f.impl().camera().pitch == Approx(camera::kDefaultPitch));
  // UTM-scale data with a local origin.
  REQUIRE(s.inspector.origin.x > 499000.0);
  REQUIRE(s.inspector.maxLocalHorizontal < 1000.0);
  REQUIRE(s.inspector.maxLocalVertical < 1000.0);
  REQUIRE(f.heap.liveCount() == kSyntheticBuffers);
}

TEST_CASE("only the latest of several rapid requests is displayed", "[engine]") {
  EngineFixture f;
  f.engine->debugLoadSyntheticCloud(30000);
  f.engine->debugLoadSyntheticCloud(31000);
  f.engine->debugLoadSyntheticCloud(32000);
  REQUIRE(f.pumpUntil([&] {
    const UiSnapshot s = f.engine->snapshot();
    return s.hasData && s.hud.status == LoadStatus::Idle && f.heap.liveCount() == kSyntheticBuffers;
  }));
  REQUIRE(f.engine->snapshot().hud.loadedPointCount == 32000);
}

TEST_CASE("results for an older request are dropped and their memory returned", "[engine]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(10000));
  f.engine->debugLoadSyntheticCloud(12000);
  f.engine->debugLoadSyntheticCloud(14000);
  REQUIRE(f.pumpUntil([&] {
    return f.engine->snapshot().hud.loadedPointCount == 14000 && f.heap.liveCount() == kSyntheticBuffers;
  }));
}

TEST_CASE("the old cloud is drawn dimmed while a new one loads", "[engine]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(5000));
  REQUIRE_FALSE(buildRenderSnapshot(*f.engine).clouds.at(0).dimmed);
  f.engine->debugLoadSyntheticCloud(6000);
  const RenderSceneSnapshot during = buildRenderSnapshot(*f.engine);
  REQUIRE(during.clouds.size() == 1);
  REQUIRE(during.clouds[0].dimmed);
  REQUIRE(during.clouds[0].pointCount == 5000);
  REQUIRE(f.pumpUntil([&] { return f.engine->snapshot().hud.loadedPointCount == 6000; }));
  REQUIRE_FALSE(buildRenderSnapshot(*f.engine).clouds.at(0).dimmed);
}

TEST_CASE("interaction settles 150 ms after the last input via nextDeadline", "[engine][timers]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(2000));
  f.settleTimers();  // the pivot marker of the first frame fades out
  REQUIRE(f.engine->nextDeadline() < 0.0);

  PointerEvent down;
  down.kind = PointerKind::LeftDown;
  f.engine->handlePointer(down);
  PointerEvent drag;
  drag.kind = PointerKind::LeftDrag;
  drag.dx = 10.0f;
  f.engine->handlePointer(drag);
  REQUIRE(f.impl().interacting());
  REQUIRE(buildRenderSnapshot(*f.engine).interacting);
  REQUIRE(f.engine->nextDeadline() == Approx(0.150));

  f.clock.advance(0.100);
  REQUIRE(f.engine->nextDeadline() == Approx(0.050));
  f.engine->handlePointer(drag);  // more input pushes the deadline out again
  REQUIRE(f.engine->nextDeadline() == Approx(0.150));

  f.clock.advance(0.149);
  f.engine->processPendingEvents();
  REQUIRE(f.impl().interacting());

  const int redrawsBefore = f.events.redraws();
  f.clock.advance(0.002);
  REQUIRE(f.engine->nextDeadline() == Approx(0.0));
  f.engine->processPendingEvents();
  REQUIRE_FALSE(f.impl().interacting());
  REQUIRE(f.events.redraws() == redrawsBefore + 1);  // full redraw requested
  // Only the pivot marker's fade-out remains, then nothing.
  f.settleTimers();
  REQUIRE(f.engine->nextDeadline() < 0.0);
  REQUIRE_FALSE(f.engine->wantsContinuousRedraw());
}

TEST_CASE("releaseAllInputs ends an in-progress drag", "[engine][input]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(2000));
  PointerEvent down;
  down.kind = PointerKind::LeftDown;
  f.engine->handlePointer(down);
  f.engine->releaseAllInputs();
  const CameraState before = f.impl().camera();
  PointerEvent drag;
  drag.kind = PointerKind::LeftDrag;
  drag.dx = 50.0f;
  drag.dy = 20.0f;
  f.engine->handlePointer(drag);
  REQUIRE(f.impl().camera().eyeWorld.x == before.eyeWorld.x);
  REQUIRE(f.impl().camera().yaw == before.yaw);
  REQUIRE_FALSE(f.engine->wantsContinuousRedraw());
}

TEST_CASE("left drag rotates around the pivot; right drag pans without moving it", "[engine][input]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(2000));
  const Vec3d pivot = f.impl().camera().pivotWorld;
  const double yaw0 = f.impl().camera().yaw;

  PointerEvent e;
  e.kind = PointerKind::LeftDown;
  f.engine->handlePointer(e);
  e.kind = PointerKind::LeftDrag;
  e.dx = 40.0f;
  f.engine->handlePointer(e);
  e.kind = PointerKind::LeftUp;
  f.engine->handlePointer(e);
  REQUIRE(f.impl().camera().yaw != yaw0);
  REQUIRE(f.impl().camera().pivotWorld.x == pivot.x);

  const Vec3d eye0 = f.impl().camera().eyeWorld;
  e.kind = PointerKind::RightDown;
  f.engine->handlePointer(e);
  e.kind = PointerKind::RightDrag;
  e.dx = 30.0f;
  e.dy = -12.0f;
  f.engine->handlePointer(e);
  REQUIRE(length(f.impl().camera().eyeWorld - eye0) > 0.0);
  REQUIRE(f.impl().camera().pivotWorld.x == pivot.x);
  REQUIRE(f.impl().camera().pivotWorld.y == pivot.y);
  REQUIRE(f.impl().camera().pivotWorld.z == pivot.z);
}

TEST_CASE("Fit Active, full extent and Reset View", "[engine][camera]") {
  EngineFixture f;
  f.engine->perform(Action::FitActive);  // no data: nothing happens, no crash
  REQUIRE_FALSE(f.engine->snapshot().hasData);

  REQUIRE(f.loadSynthetic(20000));
  CameraState& cam = f.impl().mutableCamera();
  camera::rotate(cam, degToRad(50.0), degToRad(10.0));
  camera::pan(cam, f.impl().viewport(), 200.0, 80.0, 50.0);
  const double yaw = cam.yaw;

  f.engine->perform(Action::FitActive);
  const UiSnapshot s = f.engine->snapshot();
  REQUIRE(f.impl().camera().yaw == yaw);  // orientation kept
  REQUIRE(s.hud.pivotSource == PivotSource::ActiveCenter);
  const double dRobust = length(f.impl().camera().pivotWorld - f.impl().camera().eyeWorld);

  f.engine->perform(Action::FitActiveFullExtent);
  const double dFull = length(f.impl().camera().pivotWorld - f.impl().camera().eyeWorld);
  REQUIRE(dFull >= dRobust);

  f.engine->perform(Action::ResetView);
  REQUIRE(f.impl().camera().pitch == Approx(camera::kDefaultPitch));
  // The synthetic corridor runs at 30 degrees: R lays it horizontally.
  REQUIRE(f.impl().camera().yaw == Approx(camera::yawForHorizontalAxis(degToRad(30.0))).margin(degToRad(1.0)));
}

TEST_CASE("point size steps within 1..8 pt", "[engine]") {
  EngineFixture f;
  for (int i = 0; i < 20; ++i) f.engine->perform(Action::PointSizeUp);
  REQUIRE(f.engine->snapshot().pointSizePt == 8.0f);
  for (int i = 0; i < 20; ++i) f.engine->perform(Action::PointSizeDown);
  REQUIRE(f.engine->snapshot().pointSizePt == 1.0f);
}

TEST_CASE("setViewport requests a redraw only when something changed", "[engine]") {
  EngineFixture f;
  const int before = f.events.redraws();
  f.engine->setViewport(1600, 1000, 2.0f);  // same as the fixture
  REQUIRE(f.events.redraws() == before);
  f.engine->setViewport(800, 600, 1.0f);
  REQUIRE(f.events.redraws() == before + 1);
}

TEST_CASE("no callbacks after the callback is cleared", "[engine]") {
  EngineFixture f;
  f.engine->setEventCallback(nullptr, nullptr);
  const int pending = f.events.pending();
  const int redraws = f.events.redraws();
  f.engine->debugLoadSyntheticCloud(50000);
  f.engine->setViewport(640, 480, 1.0f);
  f.engine->shutdown();  // joins the worker, so its push has happened
  REQUIRE(f.events.pending() == pending);
  REQUIRE(f.events.redraws() == redraws);
}

TEST_CASE("work queued before a callback is installed is still signalled", "[engine]") {
  EngineFixture f;
  f.engine->setEventCallback(nullptr, nullptr);
  f.engine->debugLoadSyntheticCloud(1000);
  // Wait for the worker's result to land in the queue (no callback to tell us).
  while (f.impl().queuedEventCount() == 0) std::this_thread::yield();
  EventRecorder late;
  f.engine->setEventCallback(&EventRecorder::callback, &late);
  REQUIRE(late.pending() == 1);
  f.engine->setEventCallback(nullptr, nullptr);
}

TEST_CASE("shutdown with a large job in flight cancels quickly and frees everything", "[engine]") {
  auto f = std::make_unique<EngineFixture>(1);
  f->engine->debugLoadSyntheticCloud(20'000'000);
  REQUIRE(f->heap.liveCount() == kSyntheticBuffers);
  const auto t0 = std::chrono::steady_clock::now();
  f->engine->setEventCallback(nullptr, nullptr);
  f->engine->shutdown();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  REQUIRE(ms < 2000.0);
  REQUIRE(f->heap.liveCount() == 0);
  REQUIRE(f->heap.liveBytes() == 0);
  f->engine.reset();
}

namespace {
class ThrowingAllocator final : public GpuAllocator {
 public:
  Allocation allocate(size_t, AllocationKind) override { throw std::bad_alloc(); }
  void publish(AllocationId) override {}
  void release(AllocationId) override {}
  MemoryModel memoryModel() const noexcept override { return MemoryModel::Unified; }
  void setEventSink(BackendEventSink*) noexcept override {}
};
}  // namespace

TEST_CASE("exceptions never cross the Facade; they become error codes", "[engine]") {
  ThrowingAllocator allocator;
  ManualClock clock;
  EngineConfig config;
  config.allocator = &allocator;
  config.clock = &clock;
  auto engine = makeEngine(config);
  const UiSnapshot before = engine->snapshot();
  engine->debugLoadSyntheticCloud(1000);  // noexcept: must not throw or terminate
  const UiSnapshot after = engine->snapshot();
  REQUIRE(after.lastError == ErrorCode::OutOfMemory);
  REQUIRE(after.errorSerial == before.errorSerial + 1);
  REQUIRE(after.revision > before.revision);
  REQUIRE_FALSE(after.hasData);
}

TEST_CASE("memory accounting reports in-use bytes and the default budget", "[engine]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(10000));
  const UiSnapshot s = f.engine->snapshot();
  REQUIRE(s.perf.memoryInUseBytes == 10000 * kSyntheticBytesPerPoint);
  REQUIRE(s.perf.memoryBudgetBytes == (16ull << 30) / 100 * 12);  // 12% of 16 GiB < 2 GiB

  ManualClock clock;
  EngineConfig big;
  big.clock = &clock;
  big.physicalMemoryBytes = 64ull << 30;
  auto engine = makeEngine(big);
  REQUIRE(engine->snapshot().perf.memoryBudgetBytes == (2ull << 30));  // capped at 2 GiB
}
