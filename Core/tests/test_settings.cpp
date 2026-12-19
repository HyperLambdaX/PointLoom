// The Settings window (SPEC 9.4, M7) and the folder watcher's refresh
// (SPEC 8.3, M7): values are clamped, take effect at once, and a change in
// the watched folder refreshes it by the ⌘R rules after a quiet moment.

#include <catch_amalgamated.hpp>

#include <cmath>
#include <filesystem>

#include "facade/EngineImpl.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

namespace {

const Vec3d kHere{500000.0, 3500000.0, 40.0};

struct Shown : ViewFixture {
  Shown() {
    writeTestCloud(file("a.pcd"), gridCloud(kHere, 21, 11, 1.0));
    openFolder();
    settleTimers();  // the first frame's pivot marker
  }
};

}  // namespace

TEST_CASE("settings: defaults on this Mac, clamped values, the memory budget resolved", "[settings][engine]") {
  Shown f;
  const ViewerSettings d = f.engine->defaultSettings();
  CHECK(d.memoryBudgetBytes == std::min<uint64_t>(2ull << 30, (16ull << 30) / 100 * 12));
  CHECK(d.pointBudget == 3'000'000);
  CHECK(d.rotationStepDegrees == 5.0);
  CHECK(d.smartThreshold == 3.0);
  CHECK_FALSE(d.pivotMarkerAlways);
  CHECK(d.autoPickOffscreen);
  const ViewerSettings now = f.engine->settings();
  CHECK(now.memoryBudgetBytes == d.memoryBudgetBytes);
  CHECK(now.rotationStepDegrees == Approx(5.0));

  ViewerSettings wild;
  wild.memoryBudgetBytes = 1;           // below 256 MiB
  wild.pointBudget = 10;                // below 100,000
  wild.rotationStepDegrees = 400.0;     // above 45
  wild.smartThreshold = std::nan("");   // not a number: the default
  f.engine->setSettings(wild);
  ViewerSettings s = f.engine->settings();
  CHECK(s.memoryBudgetBytes == 256ull << 20);
  CHECK(s.pointBudget == 100'000);
  CHECK(s.rotationStepDegrees == Approx(45.0));
  CHECK(s.smartThreshold == 3.0);
  CHECK(f.snap().perf.memoryBudgetBytes == 256ull << 20);  // the performance panel

  wild.memoryBudgetBytes = 1ull << 50;  // above 75% of the 16 GiB of the fixture
  f.engine->setSettings(wild);
  CHECK(f.engine->settings().memoryBudgetBytes == (16ull << 30) / 4 * 3);
  wild.memoryBudgetBytes = 0;  // back to the default
  f.engine->setSettings(wild);
  CHECK(f.engine->settings().memoryBudgetBytes == d.memoryBudgetBytes);
}

TEST_CASE("settings: the rotation step is one press of the arrow keys", "[settings][engine]") {
  Shown f;
  ViewerSettings s = f.engine->settings();
  s.rotationStepDegrees = 15.0;
  f.engine->setSettings(s);
  const double before = f.cam().yaw;
  REQUIRE(f.key(Key::Left));
  REQUIRE(f.key(Key::Left, false));
  const double turned = std::remainder(f.cam().yaw - before, 2.0 * kPi);
  CHECK(std::abs(turned) == Approx(degToRad(15.0)));
}

TEST_CASE("settings: the pivot marker can stay on screen", "[settings][engine]") {
  Shown f;
  // Overlay lines: the axis gizmo, plus the marker while it shows.
  auto markerDrawn = [&] { return buildRenderSnapshot(*f.engine).overlay.size(); };
  const size_t faded = markerDrawn();  // settled: only the axis gizmo
  ViewerSettings s = f.engine->settings();
  s.pivotMarkerAlways = true;
  f.engine->setSettings(s);
  f.settleTimers();
  const size_t always = markerDrawn();
  CHECK(always > faded);
  s.pivotMarkerAlways = false;
  f.engine->setSettings(s);
  f.settleTimers();
  CHECK(markerDrawn() == faded);
}

TEST_CASE("settings: the point budget limits frames while the camera moves", "[settings][engine]") {
  ViewFixture f;
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 400, 300, 0.1));  // 120,000 points
  f.openFolder();
  f.settleTimers();
  ViewerSettings s = f.engine->settings();
  s.pointBudget = 100'000;
  f.engine->setSettings(s);
  REQUIRE(f.key(Key::Left));  // a held arrow keeps the camera changing
  CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).pointCount == 100'000);
  REQUIRE(f.key(Key::Left, false));
  f.settleTimers();
  CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).pointCount == 120'000);  // settled: every point
}

TEST_CASE("settings: a smaller memory budget drops cached clouds", "[settings][engine][memory]") {
  ViewFixture f;
  for (const char* name : {"a.pcd", "b.pcd", "c.pcd"}) writeTestCloud(f.file(name), gridCloud(kHere, 200, 100, 0.1));
  f.openFolder();
  f.pump();  // prefetched neighbours
  REQUIRE(f.impl().cache().size() > 0);
  ViewerSettings s = f.engine->settings();
  s.memoryBudgetBytes = 256ull << 20;  // the minimum; still room for these clouds
  f.engine->setSettings(s);
  CHECK(f.impl().cache().size() == 0);  // a smaller budget starts from a clean cache
  CHECK(f.snap().hasData);             // the cloud on screen stays
}

TEST_CASE("folder watcher: a change refreshes the folder after 0.3 s of quiet", "[settings][workspace][watch]") {
  Shown f;
  REQUIRE(f.engine->fileRows().size() == 1);
  writeTestCloud(f.file("b.pcd"), gridCloud(kHere, 4, 4, 1.0));
  f.engine->notifyFolderChanged();
  f.clock.advance(0.2);
  f.engine->notifyFolderChanged();  // another change postpones the refresh
  f.clock.advance(0.2);
  f.engine->processPendingEvents();
  f.pump();
  CHECK(f.engine->fileRows().size() == 1);  // only 0.2 s since the last change
  f.clock.advance(0.11);
  f.engine->processPendingEvents();
  f.pump();
  CHECK(f.engine->fileRows().size() == 2);  // refreshed by the ⌘R rules
  CHECK(f.snap().hud.displayedName == "a.pcd");  // the selection and view stay
}

TEST_CASE("folder watcher: no workspace, or a new one, drops a pending refresh", "[settings][workspace][watch]") {
  ViewFixture f;
  f.engine->notifyFolderChanged();  // nothing open: ignored
  CHECK(f.engine->nextDeadline() < 0.0);
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 4, 4, 1.0));
  f.openFolder();
  f.settleTimers();
  f.engine->notifyFolderChanged();
  CHECK(f.engine->nextDeadline() == Approx(0.3));
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);  // a new workspace
  f.pump();
  f.settleTimers();
  CHECK(f.engine->nextDeadline() < 0.0);
}

TEST_CASE("folder watcher: continuous changes still refresh at the 2 s ceiling", "[settings][workspace][watch]") {
  Shown f;
  REQUIRE(f.engine->fileRows().size() == 1);
  writeTestCloud(f.file("b.pcd"), gridCloud(kHere, 4, 4, 1.0));
  // Events every 0.2 s would starve a pure 0.3 s debounce forever; the 2.0 s
  // max-wait ceiling forces a refresh even while events keep arriving.
  for (int i = 0; i < 9; ++i) {
    f.engine->notifyFolderChanged();
    f.clock.advance(0.2);
    f.engine->processPendingEvents();
    f.pump();
    CHECK(f.engine->fileRows().size() == 1);
  }
  // At t = 1.8 s the next change clamps the deadline to t = 2.0 s (0.2 s away).
  f.engine->notifyFolderChanged();
  CHECK(f.engine->nextDeadline() == Approx(0.2));
  f.clock.advance(0.2);
  f.engine->processPendingEvents();
  f.pump();
  CHECK(f.engine->fileRows().size() == 2);
}

TEST_CASE("folder watcher: changes during a walk do not cancel it and schedule one follow-up",
          "[settings][workspace][watch]") {
  Shown f;
  REQUIRE(f.engine->fileRows().size() == 1);
  writeTestCloud(f.file("b.pcd"), gridCloud(kHere, 4, 4, 1.0));
  f.engine->notifyFolderChanged();
  f.clock.advance(0.31);
  // Fires FolderRefresh and submits the walk to the manual IO executor without running it yet.
  f.engine->processPendingEvents();
  REQUIRE(f.io.pending() > 0);

  // Another file appears and fires a watcher event while the walk is still in flight.
  writeTestCloud(f.file("c.pcd"), gridCloud(kHere, 4, 4, 1.0));
  f.engine->notifyFolderChanged();
  CHECK(f.engine->nextDeadline() < 0.0);  // deferred until the running walk finishes

  // Complete the in-flight walk without it having been cancelled.
  f.pump();
  CHECK(f.engine->fileRows().size() >= 2);
  // A single follow-up refresh was scheduled when the walk completed.
  CHECK(f.engine->nextDeadline() == Approx(0.3));
  writeTestCloud(f.file("d.pcd"), gridCloud(kHere, 4, 4, 1.0));
  f.clock.advance(0.31);
  f.engine->processPendingEvents();
  f.pump();
  CHECK(f.engine->fileRows().size() == 4);
}

TEST_CASE("folder watcher: a refresh seeing a newer revision restarts an obsolete in-flight reload",
          "[settings][workspace][watch]") {
  Shown f;
  REQUIRE(f.snap().hud.sourcePointCount == 231);

  // Overwrite a.pcd with a larger cloud (rev 2) and trigger an auto-refresh.
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 5, 5, 1.0));
  f.engine->notifyFolderChanged();
  f.clock.advance(0.31);
  f.engine->processPendingEvents();
  // Run only the directory walk so applyRefresh starts a reload of rev 2.
  REQUIRE(f.io.runNext());
  f.engine->processPendingEvents();
  // Run the header read of rev 2 so the decode job for rev 2 is queued.
  REQUIRE(f.io.runNext());
  f.engine->processPendingEvents();

  // Overwrite a.pcd again (rev 3) while rev 2 is still queued, and run a refresh
  // that observes rev 3 before the obsolete rev 2 job finishes.
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 6, 6, 1.0));
  f.engine->notifyFolderChanged();
  f.clock.advance(0.31);
  f.engine->processPendingEvents();
  f.pump();

  CHECK(f.snap().hasData);
  CHECK(f.snap().hud.sourcePointCount == 36);
  CHECK(f.snap().hud.failure == FileError::None);
}

TEST_CASE("Rotation mode defaults to Trackball and clamps sensitivity", "[settings][camera]") {
  ManualClock clock;
  EngineConfig cfg;
  cfg.clock = &clock;
  auto engine = makeEngine(cfg);
  engine->setViewport(800, 600, 1.0f);
  engine->debugLoadSyntheticCloud(1000);

  const ViewerSettings def = engine->defaultSettings();
  CHECK(def.rotationMode == RotationMode::Trackball);
  CHECK(def.rotationSensitivity == Approx(1.0));
  CHECK(engine->settings().rotationMode == RotationMode::Trackball);

  ViewerSettings s = def;
  s.rotationMode = RotationMode::Turntable;
  s.rotationSensitivity = 99.0;  // clamped to 3.0
  engine->setSettings(s);
  CHECK(engine->settings().rotationMode == RotationMode::Turntable);
  CHECK(engine->settings().rotationSensitivity == Approx(3.0));

  s.rotationSensitivity = 0.01;  // clamped to 0.25
  engine->setSettings(s);
  CHECK(engine->settings().rotationSensitivity == Approx(0.25));

  // Restore Defaults returns Trackball and 1.0.
  engine->setSettings(engine->defaultSettings());
  CHECK(engine->settings().rotationMode == RotationMode::Trackball);
  CHECK(engine->settings().rotationSensitivity == Approx(1.0));
}

TEST_CASE("switching rotation modes preserves an unrolled, off-centre view", "[settings][camera][trackball]") {
  Shown f;
  f.pointer(PointerKind::RightDown, 800, 500);
  f.pointer(PointerKind::RightDrag, 880, 530, 80, 30);
  f.pointer(PointerKind::RightUp, 880, 530);
  f.scroll(2);
  // A vertical drag through the centre produces pitch without roll.
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 800, 560, 0, 60);
  f.pointer(PointerKind::LeftUp, 800, 560);
  const CameraState before = f.cam();
  REQUIRE(before.freeOrientation);
  const Viewport viewport{1600, 1000, 2};
  const Vec3d landmark = kHere + Vec3d{3, 2, 0};
  const auto original = camera::project(before, viewport, landmark);
  REQUIRE(original.inFront);
  for (auto mode : {RotationMode::Turntable, RotationMode::Trackball}) {
    auto settings = f.engine->settings();
    settings.rotationMode = mode;
    f.engine->setSettings(settings);
    CHECK(f.engine->settings().rotationMode == mode);
    CHECK(length(f.cam().pivotWorld - before.pivotWorld) < 1e-9);
    CHECK(length(f.cam().eyeWorld - before.eyeWorld) < 1e-9);
    const auto projected = camera::project(f.cam(), viewport, landmark);
    CHECK(projected.x == Approx(original.x).margin(1e-6));
    CHECK(projected.y == Approx(original.y).margin(1e-6));
  }
}

