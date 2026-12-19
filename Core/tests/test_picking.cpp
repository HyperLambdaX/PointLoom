// Picking the pivot (SPEC 7.3 / 8.7, SPEC 10 pivot picking). The GPU's ID
// pass is played by the CPU reference picker, so the whole protocol runs:
// request in the frame, readback through deliverPickReadback(), validation on
// the main thread.

#include <catch_amalgamated.hpp>

#include <cmath>

#include "render/PickSelection.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

namespace {

constexpr Vec3d kHere{500000.0, 3500000.0, 40.0};
constexpr uint32_t kAlt = static_cast<uint32_t>(Modifier::Alt);

/// 21 x 11 points, 1 m apart, shown with Reset View.
struct PickFixture : ViewFixture {
  std::vector<TestPoint> points;
  explicit PickFixture(Vec3d center = kHere, double spacing = 1.0, int columns = 21, int rows = 11) {
    points = gridCloud(center, columns, rows, spacing);
    writeTestCloud(file("a.pcd"), points);
    writeTestCloud(file("b.pcd"), gridCloud(center + Vec3d{2.0, 0.0, 0.0}, columns, rows, spacing));
    openFolder();
    settleTimers();
  }
  Vec3d point(int column, int row) const { return points[static_cast<size_t>(row * 21 + column)].xyz; }
};

void requireSameView(const RenderSceneSnapshot& a, const RenderSceneSnapshot& b) {
  for (int i = 0; i < 16; ++i) {
    REQUIRE(a.viewRotation.m[i] == b.viewRotation.m[i]);
    REQUIRE(a.projection.m[i] == b.projection.m[i]);
  }
  REQUIRE(a.clouds.size() == b.clouds.size());
  for (size_t c = 0; c < a.clouds.size(); ++c) {
    for (int k = 0; k < 3; ++k) REQUIRE(a.clouds[c].originRel[k] == b.clouds[c].originRel[k]);
  }
}

void requireNear(Vec3d a, Vec3d b, double eps) {
  REQUIRE(a.x == Approx(b.x).margin(eps));
  REQUIRE(a.y == Approx(b.y).margin(eps));
  REQUIRE(a.z == Approx(b.z).margin(eps));
}

}  // namespace

// ---- The selection rule ------------------------------------------------------------------

TEST_CASE("the hit nearest to the target wins; ties go to the nearer point", "[pick]") {
  // 5 x 5 window at (10, 20); target (12, 22) is its centre.
  std::vector<uint32_t> ids(25, 0);
  auto at = [&](int x, int y) -> uint32_t& { return ids[static_cast<size_t>((y - 20) * 5 + (x - 10))]; };
  auto depth = [](uint32_t id) { return id == 7 ? 5.0 : 9.0; };  // id 7 is nearer the camera
  CHECK_FALSE(render::selectPickHit(ids, 10, 20, 5, 5, 12, 22, depth).has_value());

  at(10, 20) = 3;  // a corner: distance^2 8
  auto hit = render::selectPickHit(ids, 10, 20, 5, 5, 12, 22, depth);
  REQUIRE(hit);
  CHECK(hit->id == 3);
  at(13, 22) = 4;  // distance^2 1
  hit = render::selectPickHit(ids, 10, 20, 5, 5, 12, 22, depth);
  CHECK(hit->id == 4);
  at(12, 21) = 7;  // also distance^2 1, but nearer to the camera
  hit = render::selectPickHit(ids, 10, 20, 5, 5, 12, 22, depth);
  CHECK(hit->id == 7);
  CHECK(hit->xPx == 12);
  CHECK(hit->yPx == 21);
  at(12, 22) = 9;  // the target pixel itself
  CHECK(render::selectPickHit(ids, 10, 20, 5, 5, 12, 22, depth)->id == 9);
}

// ---- P mode ------------------------------------------------------------------------------------

TEST_CASE("P, then a click on a point: the pivot moves there and the view does not jump", "[pick][engine]") {
  PickFixture f;
  CHECK(f.key(Key::P));
  CHECK(f.snap().pickingPivot);  // the App shows a crosshair
  const RenderSceneSnapshot before = f.frame();
  const FileId active = f.snap().hud.selected;

  const Vec3d target = f.point(15, 7);
  const ScreenPoint s = f.project(target);
  f.click(s.x, s.y);
  CHECK(f.impl().pickPending());
  CHECK(f.cam().pivotWorld.x != target.x);  // nothing changes before the GPU answers

  f.frame();  // the pick is rendered with this frame and answered
  CHECK(f.picksAnswered == 1);
  requireNear(f.cam().pivotWorld, target, 1e-4);
  CHECK(f.cam().pivotSource == PivotSource::Picked);
  CHECK_FALSE(f.snap().pickingPivot);  // leaves the mode
  CHECK(f.snap().hud.toast.kind == ToastKind::PivotSet);
  requireNear(f.snap().hud.pivotWorld, target, 1e-4);
  CHECK(f.snap().hud.selected == active);  // picking never changes the active cloud
  requireSameView(before, f.frame());      // acceptance: the image does not move
}

TEST_CASE("a click on empty space says so and stays in P mode; P again or Esc leaves", "[pick][engine]") {
  PickFixture f;
  const Vec3d pivot = f.cam().pivotWorld;
  CHECK(f.key(Key::P));
  f.click(5, 5);  // the top-left corner shows no point
  f.frame();
  CHECK(f.snap().hud.toast.kind == ToastKind::NoPointHere);
  CHECK(f.snap().pickingPivot);
  CHECK(f.cam().pivotWorld.x == pivot.x);

  // A drag still rotates, and the mode stays on.
  const double yaw = f.cam().yaw;
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 830, 500, 30.0f, 0.0f);
  f.pointer(PointerKind::LeftUp, 830, 500);
  CHECK(f.cam().yaw != yaw);
  CHECK(f.snap().pickingPivot);
  CHECK_FALSE(f.impl().pickPending());

  CHECK(f.key(Key::P));
  CHECK_FALSE(f.snap().pickingPivot);
  CHECK(f.key(Key::P));
  CHECK(f.key(Key::Escape));
  CHECK_FALSE(f.snap().pickingPivot);
  CHECK_FALSE(f.key(Key::Escape));  // nothing left to cancel: the key passes through
}

TEST_CASE("⌥-click centres the picked point over 200 ms, keeping distance and angle", "[pick][engine]") {
  PickFixture f;
  CHECK(f.key(Key::P));
  const Vec3d target = f.point(18, 2);
  const ScreenPoint s = f.project(target);
  const double distance = length(target - f.cam().eyeWorld);
  const double yaw = f.cam().yaw, pitch = f.cam().pitch;
  f.click(s.x, s.y, kAlt);
  f.frame();
  requireNear(f.cam().pivotWorld, target, 1e-4);
  CHECK(f.engine->wantsContinuousRedraw());  // animating
  f.clock.advance(0.1);
  f.frame();
  const ScreenPoint halfway = f.project(target);
  CHECK(std::fabs(halfway.x - 800.0) < std::fabs(s.x - 800.0));
  f.clock.advance(0.15);
  f.frame();
  const ScreenPoint done = f.project(target);
  CHECK(done.x == Approx(800.0).margin(1e-6));
  CHECK(done.y == Approx(500.0).margin(1e-6));
  CHECK(length(target - f.cam().eyeWorld) == Approx(distance));
  CHECK(f.cam().yaw == yaw);
  CHECK(f.cam().pitch == pitch);
}

TEST_CASE("⇧P takes the point at the screen centre; a double-click picks like P + click", "[pick][engine]") {
  PickFixture f;
  // Reset View put the cloud centre, a grid point, at the screen centre.
  CHECK(f.key(Key::P, true, static_cast<uint32_t>(Modifier::Shift)));
  const RenderSceneSnapshot before = f.frame();
  requireNear(f.cam().pivotWorld, f.point(10, 5), 1e-4);
  CHECK(f.cam().pivotSource == PivotSource::ScreenCenter);
  CHECK(f.snap().hud.toast.kind == ToastKind::PivotSet);
  requireSameView(before, f.frame());

  const Vec3d target = f.point(3, 8);
  const ScreenPoint s = f.project(target);
  f.click(s.x, s.y, 0, 1);
  f.click(s.x, s.y, 0, 2);
  f.frame();
  requireNear(f.cam().pivotWorld, target, 1e-4);
  CHECK(f.cam().pivotSource == PivotSource::Picked);
  CHECK_FALSE(f.snap().pickingPivot);

  // ⌥ + double-click centres too.
  const Vec3d other = f.point(19, 1);
  const ScreenPoint o = f.project(other);
  f.click(o.x, o.y, kAlt, 1);
  f.click(o.x, o.y, kAlt, 2);
  f.frame();
  f.clock.advance(0.3);
  f.frame();
  CHECK(f.project(other).x == Approx(800.0).margin(1e-6));
}

TEST_CASE("after a pan the picked point is still the pivot (SPEC 11 M3)", "[pick][engine]") {
  PickFixture f;
  CHECK(f.key(Key::P));
  const Vec3d target = f.point(16, 3);
  const ScreenPoint s = f.project(target);
  f.click(s.x, s.y);
  f.frame();
  requireNear(f.cam().pivotWorld, target, 1e-4);
  const Vec3d picked = f.cam().pivotWorld;

  f.pointer(PointerKind::RightDown, 800, 500);
  f.pointer(PointerKind::RightDrag, 900, 450, 100.0f, -50.0f);
  f.pointer(PointerKind::RightUp, 900, 450);
  CHECK(f.cam().pivotWorld.x == picked.x);
  CHECK(f.cam().pivotWorld.y == picked.y);
  CHECK(f.cam().pivotWorld.z == picked.z);
  CHECK(f.cam().pivotSource == PivotSource::Picked);

  // Rotating turns around it: its screen position stays.
  const ScreenPoint onScreen = f.project(picked);
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 860, 520, 60.0f, 20.0f);
  f.pointer(PointerKind::LeftUp, 860, 520);
  CHECK(f.cam().pivotWorld.x == picked.x);
  const ScreenPoint after = f.project(picked);
  CHECK(after.x == Approx(onScreen.x).margin(1e-6));
  CHECK(after.y == Approx(onScreen.y).margin(1e-6));
}

TEST_CASE("an old pick never changes a newer view", "[pick][engine]") {
  PickFixture f;
  const Vec3d target = f.point(15, 7);

  SECTION("switching files after the pick was sent") {
    CHECK(f.key(Key::P));
    const ScreenPoint s = f.project(target);
    f.click(s.x, s.y);
    const RenderSceneSnapshot sent = f.frame(/*answerPicks=*/false);
    REQUIRE(sent.picks.size() == 1);
    f.clock.advance(1.0);
    REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // to b.pcd
    f.pump();
    const Vec3d pivot = f.cam().pivotWorld;
    deliverPickReadback(*f.engine, renderPickWindow(sent, sent.picks[0], [&](AllocationId id) {
                          return static_cast<const PackedPosition*>(f.heap.data(id));
                        }));
    f.engine->processPendingEvents();
    CHECK(f.cam().pivotWorld.x == pivot.x);
    CHECK(f.snap().hud.toast.kind != ToastKind::PivotSet);
  }
  SECTION("a result for another request") {
    CHECK(f.key(Key::P));
    const ScreenPoint s = f.project(target);
    f.click(s.x, s.y);
    const RenderSceneSnapshot sent = f.frame(false);
    PickReadback wrong = renderPickWindow(sent, sent.picks[0], [&](AllocationId id) {
      return static_cast<const PackedPosition*>(f.heap.data(id));
    });
    ++wrong.pickRequestId;
    deliverPickReadback(*f.engine, wrong);
    f.engine->processPendingEvents();
    CHECK(f.impl().pickPending());  // still waiting for its own answer
    CHECK(f.cam().pivotSource != PivotSource::Picked);
  }
  SECTION("Esc cancels a load: a pick of that view is dropped") {
    CHECK(f.key(Key::P));
    const ScreenPoint s = f.project(target);
    f.click(s.x, s.y);
    const RenderSceneSnapshot sent = f.frame(false);
    f.clock.advance(1.0);
    REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // b starts loading
    CHECK_FALSE(f.impl().pickPending());              // the switch dropped the pick
  }
  SECTION("no answer at all: the pick is given up, P mode stays") {
    CHECK(f.key(Key::P));
    const ScreenPoint s = f.project(target);
    f.click(s.x, s.y);
    f.frame(false);
    f.clock.advance(1.01);
    f.engine->processPendingEvents();
    CHECK_FALSE(f.impl().pickPending());
    CHECK(f.snap().pickingPivot);
  }
}

TEST_CASE("the pick pass draws every loaded point with the frame's point size", "[pick][engine]") {
  PickFixture f;
  CHECK(f.key(Key::P));
  f.click(800, 500);
  const RenderSceneSnapshot s = f.frame(false);
  REQUIRE(s.picks.size() == 1);
  CHECK(s.picks[0].windowPx == 15);
  REQUIRE(s.clouds.size() == 1);
  CHECK(s.clouds[0].pickPointCount == f.impl().displayedCloud()->pointCount);
  CHECK(s.clouds[0].pickIdBase == 1);
  CHECK(s.picks[0].viewRequestId == f.impl().viewRequestId());
}

TEST_CASE("picking at 1e7 restores the point's coordinates in double", "[pick][engine][precision]") {
  PickFixture f(Vec3d{1e7, 1e7, 50.0});
  CHECK(f.key(Key::P));
  const Vec3d target = f.point(14, 9);
  const ScreenPoint s = f.project(target);
  f.click(s.x, s.y);
  f.frame();
  requireNear(f.cam().pivotWorld, target, 1e-5);  // origin (double) + local (float, |local| < 11 m)
}

TEST_CASE("framing supersedes an unanswered pick including its centering animation", "[pick][interaction-review]") {
  PickFixture f;
  const ScreenPoint screen = f.project(f.point(15, 7));
  REQUIRE(f.key(Key::P));
  f.click(screen.x, screen.y, kAlt);
  const auto sent = f.frame(false);
  REQUIRE(sent.picks.size() == 1);
  auto answer = renderPickWindow(sent, sent.picks.front(), [&](AllocationId id) {
    return static_cast<const PackedPosition*>(f.heap.data(id));
  });
  SECTION("F") { REQUIRE(f.key(Key::F)); }
  SECTION("Option F") { REQUIRE(f.key(Key::F, true, kAlt)); }
  SECTION("R") { REQUIRE(f.key(Key::R)); }
  SECTION("Shift F") { REQUIRE(f.key(Key::F, true, static_cast<uint32_t>(Modifier::Shift))); }
  const auto framed = f.frame(false);
  const auto source = f.cam().pivotSource;
  CHECK_FALSE(f.impl().pickPending());
  deliverPickReadback(*f.engine, std::move(answer));
  f.pump();
  CHECK_FALSE(f.snap().pickedPoint.valid);
  CHECK(f.cam().pivotSource == source);
  requireNear(f.cam().pivotWorld, kHere, 1e-9);
  f.clock.advance(0.3);
  requireSameView(framed, f.frame());
}

TEST_CASE("framing discards the motion waiting on an automatic pick", "[pick][interaction-review]") {
  PickFixture f;
  auto& cam = f.impl().mutableCamera();
  cam.pivotWorld = cam.eyeWorld - camera::forward(cam);
  f.scroll(1.0f);
  REQUIRE(f.impl().awaitingAutoPick());
  const auto sent = f.frame(false);
  REQUIRE(sent.picks.size() == 1);
  SECTION("F") { REQUIRE(f.key(Key::F)); }
  SECTION("R") { REQUIRE(f.key(Key::R)); }
  SECTION("Shift F") { REQUIRE(f.key(Key::F, true, static_cast<uint32_t>(Modifier::Shift))); }
  CHECK_FALSE(f.impl().awaitingAutoPick());
  const auto framed = f.frame(false);
  deliverPickReadback(*f.engine, renderPickWindow(sent, sent.picks.front(), [&](AllocationId id) {
                        return static_cast<const PackedPosition*>(f.heap.data(id));
                      }));
  f.pump();
  f.settleTimers();
  requireSameView(framed, f.frame());
}

TEST_CASE("Reset Pivot freezes the drawn frame and only cancels camera work", "[pick][engine][reset][interaction-review]") {
  PickFixture f;
  const Vec3d center = f.cam().pivotWorld;
  const Vec3d target = f.point(15, 7);
  const ScreenPoint screen = f.project(target);
  REQUIRE(f.key(Key::P));

  SECTION("a submitted click cannot replace the reset pivot") {
    f.click(screen.x, screen.y);
    const auto sent = f.frame(false);
    REQUIRE(sent.picks.size() == 1);
    REQUIRE(f.key(Key::P, true, kAlt));
    CHECK_FALSE(f.snap().pickingPivot);
    deliverPickReadback(*f.engine, renderPickWindow(sent, sent.picks.front(), [&](AllocationId id) {
                          return static_cast<const PackedPosition*>(f.heap.data(id));
                        }));
    f.pump();
    CHECK_FALSE(f.snap().pickedPoint.valid);
  }
  SECTION("an accepted point still gets its exact record") {
    f.click(screen.x, screen.y);
    f.frame();
    REQUIRE(f.snap().pickedPoint.sourceLoading);
    REQUIRE(f.key(Key::P, true, kAlt));
    f.pump();
    CHECK_FALSE(f.snap().pickedPoint.sourceLoading);
    REQUIRE(f.snap().pickedPoint.sourceLoaded);
    requireNear(f.snap().pickedPoint.sourceWorld, target, 1e-6);
  }
  SECTION("a missing source ends the Inspector read after reset") {
    f.click(screen.x, screen.y);
    f.frame();
    REQUIRE(f.snap().pickedPoint.sourceLoading);
    REQUIRE(f.key(Key::P, true, kAlt));
    REQUIRE(std::filesystem::remove(f.file("a.pcd")));
    f.pump();
    CHECK_FALSE(f.snap().pickedPoint.sourceLoading);
    CHECK_FALSE(f.snap().pickedPoint.sourceLoaded);
    CHECK(f.snap().pickedPoint.sourceUnavailable);
  }
  SECTION("a delayed record cannot move a newer automatic pivot after reset") {
    f.click(screen.x, screen.y);
    f.frame();
    REQUIRE(f.snap().pickedPoint.sourceLoading);
    REQUIRE(f.key(Key::P, true, kAlt));
    auto& cam = f.impl().mutableCamera();
    cam.pivotWorld = cam.eyeWorld - camera::forward(cam);
    f.scroll(1.0f);
    REQUIRE(f.impl().awaitingAutoPick());
    f.frame();
    REQUIRE(f.cam().pivotSource == PivotSource::ScreenCenter);
    f.pump();
    CHECK(f.snap().pickedPoint.sourceLoaded);
    requireNear(f.cam().pivotWorld, center, 1e-6);
    return;
  }
  SECTION("reset between animation frames leaves the last drawn pose intact") {
    f.click(screen.x, screen.y, kAlt);
    f.frame();
    f.clock.advance(0.080);
    const auto drawn = f.frame();
    REQUIRE(std::abs(f.project(target).x - screen.x) > 1.0);
    REQUIRE(std::abs(f.project(target).x - 800.0) > 1.0);
    f.clock.advance(0.016);
    REQUIRE(f.key(Key::P, true, kAlt));
    requireSameView(drawn, f.frame());
    f.clock.advance(0.3);
    requireSameView(drawn, f.frame());
  }
  CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
  requireNear(f.cam().pivotWorld, center, 1e-9);
}

// ---- Automatic pick when the pivot is off screen -------------------------------------------

TEST_CASE("a rotation that starts with the pivot off screen picks the screen centre first", "[pick][engine][auto]") {
  PickFixture f;
  const Vec3d centrePoint = f.point(10, 5);  // at the screen centre after Reset View
  // Put the pivot behind the camera (as a long pan could).
  CameraState& cam = f.impl().mutableCamera();
  cam.pivotWorld = cam.eyeWorld - camera::forward(cam) * 30.0;
  const CameraState before = f.cam();

  SECTION("reset drops deferred motion without replay on timeout") {
    f.scroll(1.0f);
    REQUIRE(f.impl().awaitingAutoPick());
    const auto drawn = f.frame(false);
    REQUIRE(f.key(Key::P, true, kAlt));
    CHECK_FALSE(f.impl().awaitingAutoPick());
    f.settleTimers();
    requireSameView(drawn, f.frame());
    CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
  }
  SECTION("mouse drag: the motion waits for the pick, then turns around the new pivot") {
    f.pointer(PointerKind::LeftDown, 800, 500);
    CHECK(f.impl().awaitingAutoPick());
    f.pointer(PointerKind::LeftDrag, 840, 500, 40.0f, 0.0f);
    CHECK(f.cam().yaw == before.yaw);  // held back
    f.frame();
    CHECK_FALSE(f.impl().awaitingAutoPick());
    requireNear(f.cam().pivotWorld, centrePoint, 1e-4);
    CHECK(f.cam().pivotSource == PivotSource::ScreenCenter);
    CHECK(f.cam().yaw != before.yaw);  // the drag was applied after the pick
    const ScreenPoint p = f.project(centrePoint);
    CHECK(p.x == Approx(800.0).margin(1.0));
    CHECK(p.y == Approx(500.0).margin(1.0));
  }
  SECTION("wheel zoom: one pick per gesture, zoom towards the picked point") {
    f.scroll(1.0f);  // zoom in one line
    CHECK(f.impl().awaitingAutoPick());
    f.scroll(1.0f);
    f.frame();
    requireNear(f.cam().pivotWorld, centrePoint, 1e-4);
    const double d = length(centrePoint - f.cam().eyeWorld);
    CHECK(d == Approx(length(centrePoint - before.eyeWorld) * std::exp(-2.0 * 0.12)).epsilon(1e-9));
    // The next scroll within 150 ms continues the gesture without a new pick.
    f.clock.advance(0.1);
    f.scroll(1.0f);
    CHECK_FALSE(f.impl().pickPending());
  }
  SECTION("← too") {
    CHECK(f.key(Key::Left));
    CHECK(f.impl().awaitingAutoPick());
    f.frame();
    requireNear(f.cam().pivotWorld, centrePoint, 1e-4);
    CHECK(std::remainder(f.cam().yaw - before.yaw, 2.0 * kPi) == Approx(degToRad(5.0)));
    CHECK(f.key(Key::Left, false));
  }
  SECTION("panning does not pick") {
    f.pointer(PointerKind::RightDown, 800, 500);
    f.pointer(PointerKind::RightDrag, 850, 500, 50.0f, 0.0f);
    CHECK_FALSE(f.impl().pickPending());
  }
  SECTION("no answer within 250 ms: fall back and go on") {
    f.pointer(PointerKind::LeftDown, 800, 500);
    f.pointer(PointerKind::LeftDrag, 840, 500, 40.0f, 0.0f);
    f.clock.advance(0.26);
    f.engine->processPendingEvents();
    CHECK_FALSE(f.impl().awaitingAutoPick());
    CHECK(f.cam().yaw != before.yaw);
  }
}

TEST_CASE("with the pivot on screen nothing is picked", "[pick][engine][auto]") {
  PickFixture f;
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.scroll(-1.0f);
  CHECK(f.key(Key::Right));
  CHECK_FALSE(f.impl().pickPending());
  CHECK_FALSE(f.impl().awaitingAutoPick());
}

TEST_CASE("no point at the screen centre: the fallback distance (SPEC 8.7 levels 3-4)", "[pick][engine][auto]") {
  // 4 x 4 points 10 m apart, framed: nothing within 61 x 61 px of the screen
  // centre (levels 1 and 2 miss).
  PickFixture f(kHere, 10.0, 4, 4);
  const Vec3d centre = f.impl().displayedCloud()->stats.robustBounds.center();

  SECTION("level 3: the visible cloud's robust centre sets the distance") {
    CameraState& cam = f.impl().mutableCamera();
    cam.pivotWorld = cam.eyeWorld - camera::forward(cam) * 1.0e6;  // far behind: not a usable distance
    f.pointer(PointerKind::LeftDown, 800, 500);
    f.frame();
    const double expected = length(centre - f.cam().eyeWorld);
    CHECK(length(f.cam().pivotWorld - f.cam().eyeWorld) == Approx(expected));
    const ScreenPoint p = f.project(f.cam().pivotWorld);
    CHECK(p.x == Approx(800.0).margin(1e-6));
  }
  SECTION("level 4: no cloud in view, the old pivot's distance") {
    CameraState& cam = f.impl().mutableCamera();
    cam.yaw += kPi;  // look away from the cloud; the pivot (its centre) is now behind
    const double oldDistance = length(cam.pivotWorld - cam.eyeWorld);
    f.pointer(PointerKind::LeftDown, 800, 500);
    f.frame();
    CHECK(length(f.cam().pivotWorld - f.cam().eyeWorld) == Approx(oldDistance));
  }
}

TEST_CASE("with automatic picking off, a rotation turns around the off-screen pivot", "[pick][engine][auto][settings]") {
  // SPEC 8.7: this behaviour can be turned off in Settings (M7 Settings window).
  PickFixture f;
  ViewerSettings settings = f.engine->settings();
  settings.autoPickOffscreen = false;
  f.engine->setSettings(settings);
  CHECK_FALSE(f.engine->settings().autoPickOffscreen);
  CameraState& cam = f.impl().mutableCamera();
  cam.pivotWorld = cam.eyeWorld - camera::forward(cam) * 30.0;
  const Vec3d pivot = f.cam().pivotWorld;
  const CameraState before = f.cam();
  f.pointer(PointerKind::LeftDown, 800, 500);
  CHECK_FALSE(f.impl().awaitingAutoPick());
  f.pointer(PointerKind::LeftDrag, 840, 500, 40.0f, 0.0f);
  CHECK(f.cam().yaw != before.yaw);  // applied at once
  requireNear(f.cam().pivotWorld, pivot, 1e-9);
  f.pointer(PointerKind::LeftUp, 840, 500);
}

TEST_CASE("picking a point reads back its source record for the Point Inspector", "[pick][engine][dataset]") {
  PickFixture f;
  REQUIRE_FALSE(f.snap().pickedPoint.valid);
  CHECK(f.key(Key::P));
  const Vec3d target = f.point(10, 5);
  const ScreenPoint s = f.project(target);
  f.click(s.x, s.y);
  f.frame();
  // Immediately available at display precision while the single-record IO job runs.
  REQUIRE(f.snap().pickedPoint.valid);
  CHECK(f.snap().pickedPoint.fileName == "a.pcd");
  CHECK(f.snap().pickedPoint.hasSourceIndex);
  CHECK(f.snap().pickedPoint.sourceLoading);
  // Pump the background single-record readback.
  f.pump();
  const PickedPointInfo& pp = f.snap().pickedPoint;
  CHECK(pp.sourceLoaded);
  CHECK_FALSE(pp.sourceLoading);
  CHECK_FALSE(pp.sourceUnavailable);
  requireNear(pp.sourceWorld, target, 1e-6);
  requireNear(pp.sourceWorld, f.cam().pivotWorld, 1e-9);
}

TEST_CASE("compressed point inspection reserves one LZF peak and keeps only the last pick",
          "[pick][engine][compressed][memory]") {
  ViewFixture f;
  const auto points = gridCloud(kHere, 21, 11, 1.0);
  PcdSpec spec;
  spec.format = io::PcdDataFormat::BinaryCompressed;
  spec.width = points.size();
  spec.fields = {{"x", 'F', 8}, {"y", 'F', 8}, {"z", 'F', 8}, {"intensity", 'F', 4}};
  auto fieldValue = [&](uint64_t i, size_t field, uint32_t) {
    const auto& p = points[i].xyz;
    return field == 0 ? p.x : field == 1 ? p.y : field == 2 ? p.z : static_cast<double>(i);
  };
  writePcd(f.file("a.pcd"), spec, fieldValue);
  f.openFolder();
  const auto& header = *f.impl().workspace().find(f.idOf("a.pcd"))->header;
  const uint64_t need = uint64_t{header.layout.compressedBytes} + header.layout.uncompressedBytes;
  const auto& ledger = f.impl().ledger();
  REQUIRE(need > 0);
  REQUIRE(ledger.reservedBytes() == 0);
  const uint64_t budget = ledger.usedBytes() + need;
  f.impl().setMemoryBudget(budget);
  auto pick = [&](size_t i) {
    const auto s = f.project(points[i].xyz);
    f.click(s.x, s.y, 0, 2);
    f.frame();
    REQUIRE(f.snap().pickedPoint.sourceIndex == i);
  };

  SECTION("a burst fits even with room for exactly one read") {
    for (size_t i = 110; i <= 120; ++i) {
      pick(i);
      CHECK(f.snap().pickedPoint.sourceLoading);
      CHECK(f.io.pending() == 1);
      CHECK(ledger.reservedBytes() == need);
      CHECK(ledger.committedBytes() == budget);
    }
    REQUIRE(f.io.runNext());
    CHECK(ledger.reservedBytes() == need);  // still owned until the main thread drains completion
    f.engine->processPendingEvents();
    CHECK(f.io.pending() == 1);
    CHECK(ledger.reservedBytes() == need);
    CHECK(f.snap().pickedPoint.sourceLoading);
    f.pump();
    const auto pp = f.snap().pickedPoint;
    REQUIRE(pp.sourceLoaded);
    CHECK(pp.hasIntensity);
    CHECK(pp.intensity == 120);
    requireNear(pp.sourceWorld, points[120].xyz, 1e-9);
    requireNear(f.cam().pivotWorld, pp.sourceWorld, 1e-9);
  }
  SECTION("a queued read rechecks the budget after cancellation") {
    pick(110);
    pick(120);
    f.impl().setMemoryBudget(budget - 1);
    f.pump();
    CHECK(f.snap().pickedPoint.sourceUnavailable);
    CHECK_FALSE(f.snap().pickedPoint.sourceLoading);
  }
  SECTION("insufficient headroom falls back without enqueueing a read") {
    f.impl().setMemoryBudget(budget - 1);
    pick(110);
    CHECK(f.io.pending() == 0);
    CHECK(f.snap().pickedPoint.sourceUnavailable);
  }
  SECTION("a failed read releases its reservation") {
    pick(110);
    REQUIRE(std::filesystem::remove(f.file("a.pcd")));
    f.pump();
    CHECK(f.snap().pickedPoint.sourceUnavailable);
  }
  SECTION("a rejected submission does not leave a reservation") {
    f.io.shutdown();
    pick(110);
    CHECK(f.snap().pickedPoint.sourceUnavailable);
  }
  SECTION("a workspace change discards a queued read but waits to release the running one") {
    pick(110);
    pick(120);
    f.engine->clearWorkspace();
    CHECK(ledger.reservedBytes() == need);
    CHECK(f.io.runAll() == 1);
    f.engine->processPendingEvents();
    CHECK(f.io.pending() == 0);
    CHECK_FALSE(f.snap().pickedPoint.valid);
  }
  SECTION("a file switch waits for the LZF buffers and respects a changed budget") {
    f.engine->debugSetCacheEnabled(false);
    std::filesystem::copy_file(f.file("a.pcd"), f.file("b.pcd"));
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    const auto target = f.idOf("b.pcd");
    REQUIRE(target != 0);
    const uint64_t peak = io::estimateDecodePeakBytes(header, io::planDecode(header));
    f.impl().setMemoryBudget(ledger.usedBytes() + peak);
    pick(110);
    f.clock.advance(1.0);
    f.engine->selectFile(target, false);
    REQUIRE(f.snap().hud.requested == target);
    CHECK(f.decode.pending() == 0);
    CHECK(ledger.reservedBytes() == need);
    SECTION("the full cloud fits as soon as the read finishes") {
      REQUIRE(f.io.runNext());
      f.engine->processPendingEvents();
      CHECK(f.decode.pending() == 1);
      CHECK(ledger.committedBytes() <= ledger.budget());
      f.pump();
      REQUIRE(f.snap().hud.displayed == target);
      CHECK(f.frame().clouds.at(0).pickPointCount == points.size());
    }
    SECTION("a slightly smaller budget still fits a subset") {
      f.impl().setMemoryBudget(ledger.usedBytes() + peak - 1);
      f.pump();
      REQUIRE(f.snap().hud.displayed == target);
      CHECK(f.snap().hud.status == LoadStatus::Subset);
      CHECK(ledger.committedBytes() <= ledger.budget());
    }
    SECTION("a smaller budget no longer fits even one block") {
      const uint64_t fixed = io::estimateDecodePeakBytes(header, io::planDecode(header, 0));
      f.impl().setMemoryBudget(ledger.usedBytes() + fixed - 1);
      f.pump();
      CHECK_FALSE(f.impl().loadInFlight());
      CHECK(f.snap().hud.failure == FileError::ExceedsMemoryBudget);
    }
  }
  SECTION("an overlay load waiting for a pick cannot get stuck behind a smaller cloud") {
    const bool requestLarge = GENERATE(false, true);
    const bool finishSmallFirst = !requestLarge && GENERATE(false, true);
    CAPTURE(requestLarge, finishSmallFirst);
    f.engine->debugSetCacheEnabled(false);
    std::filesystem::copy_file(f.file("a.pcd"), f.file("b.pcd"));
    spec.width = 130;
    writePcd(f.file("c.pcd"), spec, fieldValue);
    if (finishSmallFirst) writePcd(f.file("d.pcd"), spec, fieldValue);
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    REQUIRE(f.key(Key::O));
    f.pump();
    const auto large = f.idOf("b.pcd");
    const auto small = f.idOf("c.pcd");
    // B fits exactly after A's read finishes. C can start earlier, but its
    // resident buffers would then leave B too little room to ever start.
    const auto peak = io::estimateDecodePeakBytes(header, io::planDecode(header));
    f.impl().setMemoryBudget(ledger.usedBytes() + peak);
    pick(110);
    f.clock.advance(1.0);
    if (requestLarge) f.engine->selectFile(large, false);
    else f.engine->setVisible(large, true);
    REQUIRE(f.impl().loadInFlight());
    REQUIRE(f.decode.pending() == 0);
    REQUIRE(ledger.reservedBytes() == need);
    if (requestLarge) {
      f.engine->setVisible(small, true);
    } else {
      if (finishSmallFirst) f.engine->setVisible(f.idOf("d.pcd"), true);
      f.engine->selectFile(small, false);
      if (finishSmallFirst) {
        // C publishes before the pick finishes. When the pick releases its
        // buffers and B is refused, D must still get the next decode slot.
        REQUIRE(f.decode.runNext());
        f.engine->processPendingEvents();
        REQUIRE(f.snap().hud.displayed == small);
        REQUIRE(ledger.reservedBytes() == need);
      }
    }
    CHECK(ledger.committedBytes() <= ledger.budget());
    f.pump();
    const auto hud = f.snap().hud;
    const auto& visible = f.impl().visibleFiles();
    CHECK_FALSE(f.impl().loadInFlight());
    CHECK(hud.requested == 0);
    CHECK(hud.status == LoadStatus::Idle);
    CHECK(hud.selected == (requestLarge ? large : small));
    CHECK(hud.displayed == hud.selected);
    CHECK(visible.contains(f.idOf("a.pcd")));
    CHECK(visible.contains(small));
    CHECK(visible.contains(large) == requestLarge);
    if (finishSmallFirst) CHECK(visible.contains(f.idOf("d.pcd")));
    CHECK(f.frame().clouds.size() == visible.size());
    if (!requestLarge) CHECK(hud.toast.kind == ToastKind::NotEnoughMemory);
    CHECK(ledger.committedBytes() <= ledger.budget());
  }
  SECTION("a reselected file changing on disk invalidates pending point reads") {
    pick(110);
    pick(120);
    const bool removed = GENERATE(false, true);
    CAPTURE(removed);
    if (removed) {
      REQUIRE(std::filesystem::remove(f.file("a.pcd")));
    } else {
      writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 3, 3, 1.0));
    }
    f.engine->selectFile(f.idOf("a.pcd"), false);
    REQUIRE(f.io.runLast());  // finish the file's stat check before the old pick
    f.engine->processPendingEvents();
    CHECK_FALSE(f.snap().pickedPoint.valid);
    f.pump();
    CHECK_FALSE(f.snap().pickedPoint.valid);
  }
  CHECK(ledger.reservedBytes() == 0);
}
