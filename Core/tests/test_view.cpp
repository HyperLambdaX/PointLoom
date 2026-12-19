// Camera and input in the engine (SPEC 8.5 / 8.7): ← / →, the click / drag
// threshold, the Smart switch policy, centring, the pivot marker and the axis
// gizmo. Time comes from a manual clock.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "render/Overlay.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

namespace {

constexpr Vec3d kHere{500000.0, 3500000.0, 40.0};

/// A fixture with one 20 x 10 m cloud shown (Reset View done).
struct ShownCloud : ViewFixture {
  ShownCloud() {
    writeTestCloud(file("a.pcd"), gridCloud(kHere, 21, 11, 1.0));
    openFolder();
    settleTimers();  // the first frame's pivot marker
  }
};

void requireSameView(const CameraState& a, const CameraState& b) {
  REQUIRE(a.eyeWorld.x == b.eyeWorld.x);
  REQUIRE(a.eyeWorld.y == b.eyeWorld.y);
  REQUIRE(a.eyeWorld.z == b.eyeWorld.z);
  REQUIRE(a.yaw == b.yaw);
  REQUIRE(a.pitch == b.pitch);
}

}  // namespace

TEST_CASE("a fitted view follows the limiting field of view on resize", "[camera][resize]") {
  ShownCloud f;
  const CameraState wide = f.cam();
  f.engine->setViewport(400, 1000, 1.0f);
  CHECK(f.project(kHere + Vec3d{-10, 0, 0}).x > 0);
  CHECK(f.project(kHere + Vec3d{10, 0, 0}).x < 400);
  const CameraState narrow = f.cam();
  f.engine->perform(Action::FitActive);
  requireSameView(narrow, f.cam());
  f.engine->setViewport(0, 0, 1.0f);
  requireSameView(narrow, f.cam());
  f.engine->setViewport(1600, 1000, 2.0f);
  requireSameView(wide, f.cam());
}

TEST_CASE("resizing respects manual camera changes until the next fit", "[camera][resize]") {
  ShownCloud f;
  const CameraState initial = f.cam();
  SECTION("rotation") {
    REQUIRE(f.key(Key::Left));
    REQUIRE(f.key(Key::Left, false));
  }
  SECTION("pan") {
    f.pointer(PointerKind::RightDown, 800, 500);
    f.pointer(PointerKind::RightDrag, 900, 500, 100, 0);
    f.pointer(PointerKind::RightUp, 900, 500);
    REQUIRE(f.project(kHere).x == Approx(900.0));
  }
  SECTION("zoom") {
    f.scroll(1);
    REQUIRE(length(f.cam().eyeWorld - kHere) < length(initial.eyeWorld - kHere));
  }
  SECTION("picked pivot") {
    f.click(800, 500, 0, 2);
    f.frame();
    REQUIRE(f.cam().pivotSource == PivotSource::Picked);
  }
  f.settleTimers();
  const CameraState manual = f.cam();
  f.engine->setViewport(400, 1000, 1.0f);
  requireSameView(manual, f.cam());
  CHECK(f.cam().pivotSource == manual.pivotSource);
  f.engine->perform(Action::ResetView);
  const CameraState fitted = f.cam();
  f.engine->setViewport(1600, 1000, 2.0f);
  CHECK(length(f.cam().eyeWorld - kHere) < length(fitted.eyeWorld - kHere));
}

// ---- Pure camera helpers -------------------------------------------------------------

TEST_CASE("centring keeps the orientation and the distance", "[camera]") {
  CameraState cam;
  cam.eyeWorld = {500000.0, 3500000.0, 120.0};
  cam.yaw = degToRad(30.0);
  cam.pitch = degToRad(-25.0);
  Viewport vp;
  vp.widthPx = 1600;
  vp.heightPx = 1000;
  const Vec3d pivot = cam.eyeWorld + camera::forward(cam) * 80.0 + camera::right(cam) * 25.0;
  const double distance = length(pivot - cam.eyeWorld);
  cam.eyeWorld = camera::centeredEye(cam, pivot);
  REQUIRE(length(pivot - cam.eyeWorld) == Approx(distance));
  const ScreenPoint s = camera::project(cam, vp, pivot);
  REQUIRE(s.x == Approx(800.0).margin(1e-6));
  REQUIRE(s.y == Approx(500.0).margin(1e-6));
}

TEST_CASE("bounds entirely outside the frustum are detected", "[camera]") {
  CameraState cam;
  cam.eyeWorld = {0.0, 0.0, 0.0};
  cam.yaw = 0.0;  // looking along +X
  cam.pitch = 0.0;
  Viewport vp;
  vp.widthPx = 1600;
  vp.heightPx = 1000;
  auto box = [](Vec3d c, double h) { return Bounds3d::fromMinMax(c - Vec3d{h, h, h}, c + Vec3d{h, h, h}); };
  CHECK_FALSE(camera::boundsOutsideFrustum(cam, vp, box({50.0, 0.0, 0.0}, 1.0)));   // straight ahead
  CHECK(camera::boundsOutsideFrustum(cam, vp, box({-50.0, 0.0, 0.0}, 1.0)));        // behind
  CHECK(camera::boundsOutsideFrustum(cam, vp, box({10.0, 100.0, 0.0}, 1.0)));       // far to the left
  CHECK(camera::boundsOutsideFrustum(cam, vp, box({10.0, 0.0, -100.0}, 1.0)));      // far below
  CHECK_FALSE(camera::boundsOutsideFrustum(cam, vp, box({-5.0, 0.0, 0.0}, 10.0)));  // around the camera
  CHECK(camera::boundsOutsideFrustum(cam, vp, Bounds3d{}));
}

TEST_CASE("Smart policy: the separation threshold and the frustum test", "[camera][smart]") {
  CameraState cam;
  cam.eyeWorld = {0.0, -100.0, 50.0};
  cam.yaw = degToRad(90.0);
  cam.pitch = degToRad(-25.0);
  Viewport vp;
  vp.widthPx = 1600;
  vp.heightPx = 1000;
  const Bounds3d a = Bounds3d::fromMinMax({-10.0, -10.0, 0.0}, {10.0, 10.0, 0.0});  // r = sqrt(200)
  const double r = std::sqrt(200.0);
  auto shifted = [&](double dx) {
    return Bounds3d::fromMinMax({a.min.x + dx, a.min.y, a.min.z}, {a.max.x + dx, a.max.y, a.max.z});
  };
  // separation = |c1 - c2| / (r1 + r2) = dx / (2 r)
  CHECK(camera::smartFraming(cam, vp, a, shifted(2.0 * r * 2.99), 3.0) != camera::SwitchFraming::DifferentArea);
  CHECK(camera::smartFraming(cam, vp, a, shifted(2.0 * r * 3.01), 3.0) == camera::SwitchFraming::DifferentArea);
  CHECK(camera::smartFraming(cam, vp, a, shifted(5.0), 3.0) == camera::SwitchFraming::KeepView);
  // Close by but entirely outside the view (behind the camera).
  const Bounds3d behind = Bounds3d::fromMinMax({-1.0, -130.0, 49.0}, {1.0, -128.0, 51.0});
  const Bounds3d nearBehind = Bounds3d::fromMinMax({-1.0, -131.0, 49.0}, {1.0, -129.0, 51.0});
  CHECK(camera::smartFraming(cam, vp, behind, nearBehind, 3.0) == camera::SwitchFraming::OutOfView);
  // No points in the new cloud: keep; nothing shown before: frame.
  CHECK(camera::smartFraming(cam, vp, a, Bounds3d{}, 3.0) == camera::SwitchFraming::KeepView);
  CHECK(camera::smartFraming(cam, vp, Bounds3d{}, a, 3.0) == camera::SwitchFraming::DifferentArea);
  // Deterministic: the same inputs give the same answer.
  for (int i = 0; i < 10; ++i) {
    CHECK(camera::smartFraming(cam, vp, a, shifted(2.0 * r * 3.01), 3.0) == camera::SwitchFraming::DifferentArea);
  }
}

// ---- Switching files -------------------------------------------------------------------

TEST_CASE("switching files: Smart frames a different area and keeps a nearby one", "[engine][smart]") {
  ViewFixture f;
  // 1, 2 and 3 overlap; 4 is far away.
  writeTestCloud(f.file("1.pcd"), gridCloud(kHere, 11, 11, 1.0));
  writeTestCloud(f.file("2.pcd"), gridCloud(kHere + Vec3d{4.0, 0.0, 0.0}, 11, 11, 1.0));
  writeTestCloud(f.file("3.pcd"), gridCloud(kHere + Vec3d{8.0, 0.0, 0.0}, 11, 11, 1.0));
  writeTestCloud(f.file("4.pcd"), gridCloud(kHere + Vec3d{3000.0, 0.0, 0.0}, 11, 11, 1.0));
  f.openFolder();
  REQUIRE(f.snap().switchPolicy == SwitchPolicy::AlwaysFrame);
  f.engine->setSwitchPolicy(SwitchPolicy::Smart);
  REQUIRE(f.snap().switchPolicy == SwitchPolicy::Smart);

  SECTION("↓ to a nearby cloud keeps the view, the pivot moves to it") {
    const CameraState before = f.cam();
    f.clock.advance(1.0);
    REQUIRE(f.key(Key::Down, true, 0, Focus::List));
    f.pump();
    requireSameView(f.cam(), before);
    CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
    CHECK(f.cam().pivotWorld.x == Approx(kHere.x + 4.0));
    CHECK(f.snap().hud.toast.kind == ToastKind::KeptView);
  }
  SECTION("a click on a row behaves like ↓: a far cloud is framed") {
    f.select("4.pcd");
    CHECK(f.snap().hud.toast.kind == ToastKind::FramedDifferentArea);
    CHECK(std::fabs(f.cam().pivotWorld.x - (kHere.x + 3000.0)) < 1e-6);
    CHECK(camera::isInFrustum(f.cam(), f.impl().viewport(), kHere + Vec3d{3000.0, 0.0, 0.0}));
  }
  SECTION("⌘↓ always keeps the view") {
    f.select("3.pcd");
    f.clock.advance(1.0);
    const CameraState before = f.cam();
    REQUIRE(f.key(Key::Down, true, static_cast<uint32_t>(Modifier::Primary), Focus::List));  // to 4: far
    f.pump();
    REQUIRE(f.snap().hud.displayed == f.idOf("4.pcd"));
    requireSameView(f.cam(), before);
    CHECK(f.snap().hud.toast.kind == ToastKind::KeptView);
  }
  SECTION("only the cloud actually shown counts, not files skipped in between") {
    f.engine->debugSetCacheEnabled(false);  // 3 must load, not come from the cache
    f.select("4.pcd");  // far area framed
    // From 4, ↑↑ quickly to 2: 3 is skipped and never shown. Compared with 4,
    // the cloud on screen, 2 is a different area; compared with the skipped 3
    // it would merely be out of view.
    f.clock.advance(1.0);
    REQUIRE(f.key(Key::Up, true, 0, Focus::List));  // 3: loads at once
    f.clock.advance(0.02);
    REQUIRE(f.key(Key::Up, true, 0, Focus::List));  // 2: debounced
    f.clock.advance(0.1);
    f.pump();
    REQUIRE(f.snap().hud.displayed == f.idOf("2.pcd"));
    CHECK(f.snap().hud.toast.kind == ToastKind::FramedDifferentArea);
    CHECK(camera::isInFrustum(f.cam(), f.impl().viewport(), kHere + Vec3d{4.0, 0.0, 0.0}));
  }
  SECTION("a nearby cloud outside the view is framed too") {
    // Turn away from the clouds, then switch to the overlapping neighbour.
    f.impl().mutableCamera().yaw += kPi;
    f.clock.advance(1.0);
    REQUIRE(f.key(Key::Down, true, 0, Focus::List));
    f.pump();
    CHECK(f.snap().hud.toast.kind == ToastKind::FramedOutOfView);
  }
  SECTION("the threshold is a parameter") {
    f.impl().setSmartThreshold(1e9);
    f.select("4.pcd");  // still framed: it was outside the view
    CHECK(f.snap().hud.toast.kind == ToastKind::FramedOutOfView);
  }
  SECTION("Always Frame and Keep View") {
    f.engine->setSwitchPolicy(SwitchPolicy::AlwaysFrame);
    f.select("2.pcd");
    CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
    f.engine->setSwitchPolicy(SwitchPolicy::KeepView);
    const CameraState before = f.cam();
    f.select("4.pcd");
    requireSameView(f.cam(), before);
    CHECK(f.snap().hud.toast.kind == ToastKind::KeptView);
  }
  SECTION("a double-click on a row always frames") {
    f.select("2.pcd", /*doubleClick=*/true);
    CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
  }
  SECTION("a double-click frames even when its first click already showed the file") {
    // The list reports the first click as a selection change; a small file is
    // on screen before the second click calls the list's primary action.
    f.select("2.pcd");
    REQUIRE(f.snap().hud.displayed == f.idOf("2.pcd"));
    REQUIRE(f.snap().hud.toast.kind == ToastKind::KeptView);
    const uint64_t serial = f.snap().hud.toast.serial;
    f.clock.advance(0.3);
    f.engine->selectFile(f.idOf("2.pcd"), true);
    f.pump();
    CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
    CHECK(f.snap().hud.toast.serial > serial);
    // Framed exactly as F frames it.
    const CameraState framed = f.cam();
    REQUIRE(f.key(Key::F));
    requireSameView(f.cam(), framed);
  }
  SECTION("a double-click on the row already on screen frames it") {
    const FileId shown = f.idOf("1.pcd");
    REQUIRE(f.snap().hud.displayed == shown);
    f.impl().mutableCamera().eyeWorld = f.cam().eyeWorld + Vec3d{40.0, -25.0, 10.0};
    const CameraState away = f.cam();
    // A click on the selected row selects it again (ReselectMonitor), then the
    // second click arrives.
    f.engine->selectFile(shown, false);
    f.pump();
    requireSameView(f.cam(), away);
    f.engine->selectFile(shown, true);
    f.pump();
    CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
    CHECK(f.cam().eyeWorld.x != away.eyeWorld.x);
    CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
    const CameraState framed = f.cam();
    REQUIRE(f.key(Key::F));
    requireSameView(f.cam(), framed);
  }
}

// ---- Zoom at the lower limit ---------------------------------------------------------------

TEST_CASE("at the closest distance each wheel notch creeps forward a little", "[engine][camera][zoom]") {
  // SPEC 8.7: past the lower limit the camera and the pivot move forward
  // together, so zooming on eventually passes the point zoomed at. That is
  // intended, but it must take many notches: one notch moves at most 12 % of
  // the limit (1 - e^-0.12 = 11.3 % now), so passing the point takes at least 9.
  ShownCloud f;
  auto distance = [&] { return length(f.cam().pivotWorld - f.cam().eyeWorld); };
  // Zoom in one notch at a time until the distance stops shrinking: the limit
  // (its formula is tested in test_camera.cpp).
  double previous = distance();
  for (int i = 0; i < 500; ++i) {
    f.scroll(1.0f);
    if (std::fabs(distance() - previous) <= 1e-9 * previous) break;
    previous = distance();
  }
  const double limit = distance();
  REQUIRE(limit < 0.05);  // centimetres for this 20 m cloud, not stuck far away

  // The point the wheel zooms at is now exactly one limit ahead.
  const Vec3d target = f.cam().pivotWorld;
  const Vec3d dir = (target - f.cam().eyeWorld) / limit;
  const Vec3d before = f.cam().eyeWorld;
  f.scroll(1.0f);
  const double step = dot(f.cam().eyeWorld - before, dir);
  CHECK(step > 0.0);  // not stuck
  CHECK(step <= 0.12 * limit);
  CHECK(step == Approx(limit * (1.0 - std::exp(-0.12))));
  CHECK(distance() == Approx(limit));
  CHECK(f.cam().pivotSource == PivotSource::ScreenCenter);

  int notches = 1;
  while (dot(target - f.cam().eyeWorld, dir) > 0.0 && notches < 100) {
    f.scroll(1.0f);
    ++notches;
  }
  CHECK(notches >= 9);
  CHECK(notches < 100);  // it does get through
}

// ---- ← / → -------------------------------------------------------------------------------

TEST_CASE("← and → turn 5 degrees, then 90 degrees per second while held", "[engine][input][keys]") {
  ShownCloud f;
  const double yaw0 = f.cam().yaw;
  const Vec3d pivot = f.cam().pivotWorld;
  const ScreenPoint pivotOnScreen = f.project(pivot);

  REQUIRE(f.key(Key::Right));
  CHECK(std::remainder(f.cam().yaw - yaw0, 2.0 * kPi) == Approx(degToRad(-5.0)));  // like dragging right
  CHECK_FALSE(f.engine->wantsContinuousRedraw());
  CHECK(f.key(Key::Right, true, 0, Focus::Viewport, /*repeat=*/true));  // swallowed, ignored
  CHECK(std::remainder(f.cam().yaw - yaw0, 2.0 * kPi) == Approx(degToRad(-5.0)));

  // After 200 ms the rotation goes on by itself, driven by the frames.
  f.clock.advance(0.2);
  f.engine->processPendingEvents();
  CHECK(f.engine->wantsContinuousRedraw());
  f.frame();
  const double start = f.cam().yaw;
  for (int i = 0; i < 30; ++i) {
    f.clock.advance(1.0 / 60.0);
    f.frame();
  }
  CHECK(std::remainder(f.cam().yaw - start, 2.0 * kPi) == Approx(degToRad(-45.0)).margin(1e-9));  // 0.5 s
  // The pivot stays where it is on screen.
  const ScreenPoint after = f.project(pivot);
  CHECK(after.x == Approx(pivotOnScreen.x).margin(1e-6));
  CHECK(after.y == Approx(pivotOnScreen.y).margin(1e-6));

  // Releasing stops at once, even with the focus somewhere else by now.
  CHECK(f.key(Key::Right, false, 0, Focus::TextField));
  CHECK_FALSE(f.engine->wantsContinuousRedraw());
  const double stopped = f.cam().yaw;
  f.clock.advance(0.5);
  f.frame();
  CHECK(f.cam().yaw == stopped);

  // ← turns the other way; a quick tap is 5 degrees only.
  REQUIRE(f.key(Key::Left));
  f.clock.advance(0.1);
  REQUIRE(f.key(Key::Left, false));
  f.settleTimers();
  f.frame();
  CHECK(std::remainder(f.cam().yaw - stopped, 2.0 * kPi) == Approx(degToRad(5.0)));
}

TEST_CASE("← / → are ignored in text fields and with modifiers; releaseAllInputs stops them", "[engine][input][keys]") {
  ShownCloud f;
  const double yaw0 = f.cam().yaw;
  CHECK_FALSE(f.key(Key::Left, true, 0, Focus::TextField));
  CHECK_FALSE(f.key(Key::Left, true, 0, Focus::Modal));
  CHECK_FALSE(f.key(Key::Left, true, static_cast<uint32_t>(Modifier::Primary)));
  CHECK_FALSE(f.key(Key::Left, true, static_cast<uint32_t>(Modifier::Shift)));
  CHECK(f.cam().yaw == yaw0);
  CHECK(f.key(Key::Left, true, 0, Focus::List));  // the list rotates the view too
  f.clock.advance(0.3);
  f.engine->processPendingEvents();
  REQUIRE(f.engine->wantsContinuousRedraw());
  f.engine->releaseAllInputs();  // the window lost focus
  CHECK_FALSE(f.engine->wantsContinuousRedraw());
  const double yaw = f.cam().yaw;
  f.clock.advance(0.5);
  f.frame();
  CHECK(f.cam().yaw == yaw);
}

// ---- Pointer ------------------------------------------------------------------------------

TEST_CASE("a press that moves at most 3 px is a click, not a drag", "[engine][input]") {
  ShownCloud f;
  ViewerSettings vs = f.engine->settings();
  vs.rotationMode = RotationMode::Turntable;
  f.engine->setSettings(vs);
  const CameraState before = f.cam();
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 801, 501, 1.0f, 1.0f);
  f.pointer(PointerKind::LeftDrag, 802, 502, 1.0f, 1.0f);  // 2.8 px so far
  requireSameView(f.cam(), before);
  f.pointer(PointerKind::LeftDrag, 803, 503, 1.0f, 1.0f);  // past 3 px: everything so far applies
  const double turned = std::remainder(f.cam().yaw - before.yaw, 2.0 * kPi);
  CHECK(turned == Approx(-3.0 * degToRad(0.3) / 2.0));  // 3 px at 0.3 degrees per point, 2x
  f.pointer(PointerKind::LeftUp, 803, 503);

  // Right drag pans the same way.
  const CameraState beforePan = f.cam();
  f.pointer(PointerKind::RightDown, 800, 500);
  f.pointer(PointerKind::RightDrag, 802, 500, 2.0f, 0.0f);
  requireSameView(f.cam(), beforePan);
  f.pointer(PointerKind::RightDrag, 806, 500, 4.0f, 0.0f);
  CHECK(f.cam().eyeWorld.x != beforePan.eyeWorld.x);
  CHECK(f.cam().pivotWorld.x == beforePan.pivotWorld.x);  // panning never moves the pivot
}

// ---- Overlays --------------------------------------------------------------------------

TEST_CASE("the pivot marker shows when the pivot changes and fades after a second", "[engine][overlay]") {
  ShownCloud f;
  CHECK_FALSE(f.engine->wantsContinuousRedraw());
  const size_t gizmoLines = f.frame().overlay.size();  // the axis gizmo only
  CHECK(gizmoLines > 3);

  f.engine->perform(Action::FitActive);  // the pivot is set again
  RenderSceneSnapshot s = f.frame();
  REQUIRE(s.overlay.size() > gizmoLines);
  // The marker is centred on the pivot's projection.
  const ScreenPoint p = f.project(f.cam().pivotWorld);
  float minX = 1e9f, maxX = -1e9f;
  for (size_t i = 0; i + gizmoLines < s.overlay.size(); ++i) {
    minX = std::min({minX, s.overlay[i].x0, s.overlay[i].x1});
    maxX = std::max({maxX, s.overlay[i].x0, s.overlay[i].x1});
  }
  CHECK((minX + maxX) / 2.0f == Approx(p.x).margin(0.01));
  CHECK(s.overlay.front().alpha == 1.0f);

  f.clock.advance(1.0);
  f.engine->processPendingEvents();
  CHECK(f.engine->wantsContinuousRedraw());  // fading: every frame
  f.clock.advance(0.15);
  s = f.frame();
  CHECK(s.overlay.front().alpha == Approx(0.5f).margin(0.01f));
  f.clock.advance(0.2);
  f.engine->processPendingEvents();
  CHECK_FALSE(f.engine->wantsContinuousRedraw());
  CHECK(f.frame().overlay.size() == gizmoLines);  // gone

  // Rotating shows it again.
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 840, 500, 40.0f, 0.0f);
  CHECK(f.frame().overlay.size() > gizmoLines);
}

TEST_CASE("the axis gizmo turns with the view", "[overlay]") {
  CameraState cam;
  Viewport vp;
  vp.widthPx = 1600;
  vp.heightPx = 1000;
  vp.backingScale = 2.0;
  cam.yaw = degToRad(90.0);  // looking along +Y: X points right, Z up
  cam.pitch = 0.0;
  std::vector<OverlayLine> lines;
  render::appendAxisGizmo(lines, cam, vp);
  const double cx = vp.widthPx - (render::kAxisGizmoMarginPt + render::kAxisGizmoRadiusPt) * 2.0;
  const double cy = vp.heightPx - (render::kAxisGizmoMarginPt + render::kAxisGizmoRadiusPt) * 2.0;
  auto axis = [&](Color8 color) -> const OverlayLine* {
    for (const OverlayLine& l : lines) {
      if (l.color.r == color.r && l.color.g == color.g && l.color.b == color.b && l.x0 == static_cast<float>(cx) &&
          l.y0 == static_cast<float>(cy)) {
        return &l;
      }
    }
    return nullptr;
  };
  const OverlayLine* x = axis({236, 84, 84});
  const OverlayLine* z = axis({92, 152, 255});
  REQUIRE(x != nullptr);
  REQUIRE(z != nullptr);
  CHECK(x->x1 > x->x0 + 40.0f);                  // X to the right
  CHECK(x->y1 == Approx(x->y0).margin(1e-3));
  CHECK(z->y1 < z->y0 - 40.0f);                  // Z up (screen y grows downward)
  CHECK(z->x1 == Approx(z->x0).margin(1e-3));
}

TEST_CASE("Option+P ResetPivot restores active cloud center without moving the camera",
          "[engine][pivot][reset]") {
  ViewFixture f;
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 11, 11, 1.0));
  writeTestCloud(f.file("b.pcd"), gridCloud(kHere + Vec3d{20.0, 0.0, 0.0}, 11, 11, 1.0));
  f.openFolder();
  REQUIRE(f.snap().canResetPivot);

  SECTION("preserves camera pose and projected screen points in Single and Overlay") {
    const Vec3d manualPivot = kHere + Vec3d{3.0, 4.0, 0.5};
    f.impl().mutableCamera().pivotWorld = manualPivot;
    f.impl().mutableCamera().pivotSource = PivotSource::Picked;
    const CameraState before = f.cam();
    const Vec3d probe = kHere + Vec3d{2.0, -3.0, 0.0};
    const ScreenPoint projBefore = camera::project(before, f.impl().viewport(), probe);

    REQUIRE(f.key(Key::P, true, static_cast<uint32_t>(Modifier::Alt), Focus::Viewport));
    requireSameView(f.cam(), before);
    CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
    CHECK(f.cam().pivotWorld.x == Approx(kHere.x).margin(1e-6));
    CHECK(f.cam().pivotWorld.y == Approx(kHere.y).margin(1e-6));
    const ScreenPoint projAfter = camera::project(f.cam(), f.impl().viewport(), probe);
    CHECK(projAfter.x == Approx(projBefore.x).margin(1e-6));
    CHECK(projAfter.y == Approx(projBefore.y).margin(1e-6));

    // Also works in Overlay mode for the active cloud.
    f.engine->perform(Action::ToggleOverlayMode);
    f.impl().mutableCamera().pivotWorld = manualPivot;
    f.impl().mutableCamera().pivotSource = PivotSource::Picked;
    const CameraState beforeOv = f.cam();
    REQUIRE(f.key(Key::P, true, static_cast<uint32_t>(Modifier::Alt), Focus::Viewport));
    requireSameView(f.cam(), beforeOv);
    CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
    CHECK(f.cam().pivotWorld.x == Approx(kHere.x).margin(1e-6));
  }

  SECTION("the old cloud is not a reset target during a switch") {
    f.engine->debugSetCacheEnabled(false);
    f.engine->selectFile(f.idOf("b.pcd"), false);
    REQUIRE(f.snap().hud.displayed != f.snap().hud.selected);
    CHECK_FALSE(f.snap().canResetPivot);
    CHECK_FALSE(f.key(Key::P, true, static_cast<uint32_t>(Modifier::Alt)));
    f.pump();
    CHECK(f.snap().canResetPivot);
  }
}

TEST_CASE("switch policy: Smart A->B->A has zero drift and default Always Frame centers across 10 roundtrips",
          "[engine][switch]") {
  ViewFixture f;
  // Two nearby clouds in the same area with offset centers (mirrors adjacent DJI Terra blocks).
  const Vec3d centerA = kHere;
  const Vec3d centerB = kHere + Vec3d{6.0, 2.0, 0.0};
  writeTestCloud(f.file("a.pcd"), gridCloud(centerA, 11, 11, 1.0));
  writeTestCloud(f.file("b.pcd"), gridCloud(centerB, 11, 11, 1.0));
  f.openFolder();
  REQUIRE(f.snap().switchPolicy == SwitchPolicy::AlwaysFrame);

  SECTION("Smart A->B->A with fixed viewport and no camera movement returns A to identical projection") {
    f.engine->setSwitchPolicy(SwitchPolicy::Smart);
    f.engine->perform(Action::FitActive);
    const CameraState camAtA = f.cam();
    const ScreenPoint projABefore = camera::project(camAtA, f.impl().viewport(), centerA);

    f.select("b.pcd");
    CHECK(f.snap().hud.toast.kind == ToastKind::KeptView);
    requireSameView(f.cam(), camAtA);

    f.select("a.pcd");
    CHECK(f.snap().hud.toast.kind == ToastKind::KeptView);
    requireSameView(f.cam(), camAtA);
    const ScreenPoint projAAfter = camera::project(f.cam(), f.impl().viewport(), centerA);
    CHECK(projAAfter.x == Approx(projABefore.x).margin(1e-6));
    CHECK(projAAfter.y == Approx(projABefore.y).margin(1e-6));
  }

  SECTION("Always Frame A->B->A across 10 roundtrips keeps active robust center within 1 physical px") {
    const Viewport vp = f.impl().viewport();
    const double yaw0 = f.cam().yaw;
    const double pitch0 = f.cam().pitch;
    for (int i = 0; i < 10; ++i) {
      f.select("b.pcd");
      CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
      const ScreenPoint pb = camera::project(f.cam(), vp, centerB);
      CHECK(std::fabs(pb.x - vp.widthPx * 0.5) <= 1.0);
      CHECK(std::fabs(pb.y - vp.heightPx * 0.5) <= 1.0);
      CHECK(f.cam().yaw == Approx(yaw0).margin(1e-6));
      CHECK(f.cam().pitch == Approx(pitch0).margin(1e-6));

      f.select("a.pcd");
      CHECK(f.snap().hud.toast.kind == ToastKind::Framed);
      const ScreenPoint pa = camera::project(f.cam(), vp, centerA);
      CHECK(std::fabs(pa.x - vp.widthPx * 0.5) <= 1.0);
      CHECK(std::fabs(pa.y - vp.heightPx * 0.5) <= 1.0);
      CHECK(f.cam().yaw == Approx(yaw0).margin(1e-6));
      CHECK(f.cam().pitch == Approx(pitch0).margin(1e-6));
    }
  }
}

TEST_CASE("Added Files are refreshed independently of directory scans", "[workspace][interaction-review]") {
  ShownCloud f;
  TempDir results;
  const auto path = results.path() / "a.pcd";  // Same basename as the active file.
  writeTestCloud(path, gridCloud(kHere, 3, 3, 1.0));
  const auto active = f.snap().hud.selected;
  const auto picked = f.project(kHere + Vec3d{2, 1, 0});
  REQUIRE(f.key(Key::P));
  f.click(picked.x, picked.y);
  f.frame();
  f.pump();
  REQUIRE(f.cam().pivotSource == PivotSource::Picked);
  const auto camera = f.cam();
  REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
  f.pump();
  const auto added = f.impl().workspace().idForCanonicalPath(path);
  REQUIRE(added != active);
  REQUIRE(f.impl().overlayClouds().at(added).pointCount == 9);
  SECTION("deletion drops the row and GPU layer") {
    REQUIRE(std::filesystem::remove(path));
    SECTION("manual refresh") {
      f.engine->perform(Action::ReloadFolder);
      f.pump();
      CHECK(f.impl().workspace().find(added) == nullptr);
    }
    SECTION("drop raced with deletion") {
      REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::NotFound);
    }
    f.pump();
    CHECK(f.snap().totalFiles == 1);
    CHECK(f.snap().hud.visibleCount == 1);
    CHECK(f.frame().clouds.size() == 1);
    writeTestCloud(path, gridCloud(kHere, 4, 7, 1.0));
    REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
    f.pump();
    CHECK(f.impl().overlayClouds().at(added).pointCount == 28);
    CHECK(f.snap().totalFiles == 2);
  }
  SECTION("a corrupt replacement leaves only the original visible, then recovers") {
    std::filesystem::resize_file(path, 5);
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    CHECK(f.frame().clouds.size() == 1);
    CHECK(f.engine->fileRows().back().state == RowState::Failed);
    writeTestCloud(path, gridCloud(kHere, 4, 7, 1.0));
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    CHECK(f.impl().overlayClouds().at(added).pointCount == 28);
  }
  SECTION("a hidden cached layer is invalidated before it can be shown again") {
    f.engine->setVisible(added, false);
    f.pump();
    REQUIRE(f.impl().cache().contains(added));
    writeTestCloud(path, gridCloud(kHere, 4, 7, 1.0));
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    CHECK_FALSE(f.impl().cache().contains(added));
    f.engine->setVisible(added, true);
    f.pump();
    CHECK(f.impl().overlayClouds().at(added).pointCount == 28);
  }
  SECTION("replacement keeps the existing ID and refreshes both header and points") {
    writeTestCloud(path, gridCloud(kHere, 5, 7, 1.0));
    SECTION("manual refresh") {
      f.engine->perform(Action::ReloadFolder);
      f.pump();
      CHECK(f.impl().workspace().idForCanonicalPath(path) == added);
    }
    SECTION("parent directory notification") {
      CHECK(f.snap().watchedFolders.size() == 2);
      f.engine->notifyFolderChanged();
      f.clock.advance(0.31);
      f.engine->processPendingEvents();
    }
    SECTION("same file dropped onto the viewport") {
      REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
    }
    SECTION("same file dropped onto the sidebar") {
      REQUIRE(f.engine->addFile(path.string().c_str(), false) == OpenResult::Opened);
    }
    f.pump();
    CHECK(f.snap().totalFiles == 2);
    CHECK(f.engine->fileRows().back().pointCount == 35);
    REQUIRE(f.impl().overlayClouds().contains(added));
    CHECK(f.impl().overlayClouds().at(added).pointCount == 35);
  }
  CHECK(f.snap().hud.selected == active);
  CHECK(f.snap().hud.displayed == active);
  CHECK(f.cam().pivotSource == camera.pivotSource);
  CHECK(length(f.cam().pivotWorld - camera.pivotWorld) == 0.0);
  requireSameView(f.cam(), camera);
}

TEST_CASE("refresh of an active Added File preserves manual view and discards stale records",
          "[workspace][interaction-review]") {
  ShownCloud f;
  TempDir results;
  const auto path = results.path() / "wire.pcd";
  writeTestCloud(path, gridCloud(kHere, 9, 9, 1.0));
  REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
  f.pump();
  const auto wire = f.impl().workspace().idForCanonicalPath(path);
  const auto original = f.snap().hud.selected;
  f.engine->selectFile(wire, false);
  f.pump();
  REQUIRE(f.snap().hud.displayed == wire);
  f.engine->setVisible(original, false);
  f.pump();
  const auto p = f.project(kHere + Vec3d{2, 1, 0});
  REQUIRE(f.key(Key::P));
  f.click(p.x, p.y);
  f.frame();
  REQUIRE(f.snap().pickedPoint.sourceLoading);
  const auto camera = f.cam();
  const auto mtime = std::filesystem::last_write_time(path);
  writeTestCloud(path, gridCloud(kHere + Vec3d{1, 0, 0}, 9, 9, 1.0));
  std::filesystem::last_write_time(path, mtime + std::chrono::seconds(2));
  SECTION("same byte count and newer modification time") {
    REQUIRE(f.impl().displayedCloud()->revision.size == std::filesystem::file_size(path));
    f.engine->perform(Action::ReloadFolder);
  }
  SECTION("cancelling a reload cannot resurrect stale geometry") {
    REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
    REQUIRE(f.snap().hud.requested == wire);
    f.engine->perform(Action::CancelLoad);
    f.pump();
    CHECK(f.frame().clouds.empty());
    f.engine->perform(Action::ReloadFolder);
  }
  SECTION("drop over queued earlier revisions") {
    f.engine->perform(Action::ReloadFolder);
    f.io.runAll();
    writeTestCloud(path, gridCloud(kHere + Vec3d{1, 0, 0}, 7, 7, 1.0));
    REQUIRE(f.engine->addFile(path.string().c_str(), true) == OpenResult::Opened);
    f.pump();
    CHECK(f.snap().hud.sourcePointCount == 49);
  }
  f.pump();
  REQUIRE(f.snap().hud.displayed == wire);
  CHECK_FALSE(f.snap().pickedPoint.valid);
  CHECK(f.impl().displayedCloud()->stats.robustBounds.center().x == kHere.x + 1);
  CHECK(f.cam().pivotSource == PivotSource::Picked);
  CHECK(length(f.cam().pivotWorld - camera.pivotWorld) == 0.0);
  requireSameView(f.cam(), camera);
}

TEST_CASE("a refresh during a viewport folder drop still overlays the dropped clouds",
          "[workspace][overlay][refresh]") {
  ShownCloud f;
  TempDir results;
  const auto wire = results.path() / "wire.pcd";
  writeTestCloud(wire, gridCloud(kHere, 3, 3, 1.0));
  const auto active = f.snap().hud.selected;
  const auto camera = f.cam();
  writeTestCloud(f.file("new.pcd"), gridCloud(kHere, 4, 4, 1.0));
  const bool automatic = GENERATE(false, true);
  CAPTURE(automatic);
  if (automatic) f.engine->notifyFolderChanged();  // schedule before the drop, fire during its scan
  REQUIRE(f.engine->addFolder(results.path().c_str(), true) == OpenResult::Opened);
  REQUIRE(f.snap().scanning);
  if (automatic) {
    REQUIRE(f.io.runNext());  // the timer fires before the queued listing is processed
    f.clock.advance(0.31);
    f.engine->processPendingEvents();
  } else {
    f.engine->perform(Action::ReloadFolder);
  }
  f.pump();
  CHECK_FALSE(f.snap().scanning);
  CHECK(f.snap().mode == DisplayMode::Overlay);
  CHECK(f.snap().hud.selected == active);
  CHECK(f.snap().totalFiles == 3);  // the original folder was refreshed, too
  CHECK(f.snap().hud.visibleCount == 2);
  CHECK(f.impl().overlayClouds().contains(f.impl().workspace().idForCanonicalPath(wire)));
  CHECK(f.frame().clouds.size() == 2);
  requireSameView(f.cam(), camera);

  // The one-time drop must not apply to files created later in the same folder.
  writeTestCloud(results.path() / "later.pcd", gridCloud(kHere, 6, 6, 1.0));
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().totalFiles == 4);
  CHECK(f.snap().hud.visibleCount == 2);
}

TEST_CASE("a queued folder drop does not let an obsolete refresh remove the active cloud",
          "[workspace][overlay][refresh]") {
  ShownCloud f;
  TempDir results;
  const auto wire = results.path() / "wire.pcd";
  writeTestCloud(wire, gridCloud(kHere, 3, 3, 1.0));
  const auto active = f.snap().hud.selected;
  const auto camera = f.cam();

  // The first listing saw a gap during a replacement. Its result is still queued.
  std::filesystem::rename(f.file("a.pcd"), f.file("a.tmp"));
  f.engine->perform(Action::ReloadFolder);
  REQUIRE(f.io.runNext());
  std::filesystem::rename(f.file("a.tmp"), f.file("a.pcd"));
  writeTestCloud(f.file("new.pcd"), gridCloud(kHere, 4, 4, 1.0));
  const bool viewport = GENERATE(false, true);
  REQUIRE(f.engine->addFolder(results.path().c_str(), viewport) == OpenResult::Opened);
  f.engine->perform(Action::ReloadFolder);
  f.pump();

  CHECK_FALSE(f.snap().scanning);
  CHECK(f.snap().totalFiles == 3);
  CHECK(f.snap().hud.selected == active);
  CHECK(f.snap().hud.displayed == active);
  CHECK(f.impl().overlayClouds().contains(f.impl().workspace().idForCanonicalPath(wire)) == viewport);
  CHECK(f.frame().clouds.size() == (viewport ? 2u : 1u));
  requireSameView(f.cam(), camera);
}

TEST_CASE("replacing the initial refresh opens the primary folder before a queued viewport drop",
          "[workspace][overlay][refresh]") {
  ViewFixture f;
  TempDir results;
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 3, 3, 1.0));
  writeTestCloud(results.path() / "wire.pcd", gridCloud(kHere, 4, 4, 1.0));
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.engine->perform(Action::ReloadFolder);
  REQUIRE(f.engine->addFolder(results.path().c_str(), true) == OpenResult::Opened);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().hud.selected == f.idOf("a.pcd"));
  CHECK(f.snap().hud.visibleCount == 2);
  CHECK(f.frame().clouds.size() == 2);
}

TEST_CASE("refresh keeps queued viewport drops distinct from sidebar additions and later visibility changes",
          "[workspace][overlay][refresh]") {
  ShownCloud f;
  TempDir first, sidebar, last;
  const auto wire = first.path() / "wire.pcd";
  const auto tower = last.path() / "tower.pcd";
  writeTestCloud(wire, gridCloud(kHere, 3, 3, 1.0));
  writeTestCloud(sidebar.path() / "side.pcd", gridCloud(kHere, 4, 4, 1.0));
  writeTestCloud(tower, gridCloud(kHere, 5, 5, 1.0));
  REQUIRE(f.engine->addFolder(first.path().c_str(), true) == OpenResult::Opened);
  REQUIRE(f.engine->addFolder(sidebar.path().c_str(), false) == OpenResult::Opened);
  REQUIRE(f.engine->addFolder(last.path().c_str(), true) == OpenResult::Opened);
  REQUIRE(f.io.runNext());
  f.engine->processPendingEvents();  // only the first folder has been listed
  REQUIRE(f.snap().hud.visibleCount == 2);
  const auto hidden = f.impl().workspace().idForCanonicalPath(wire);
  f.engine->setVisible(hidden, false);
  f.engine->perform(Action::ReloadFolder);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().totalFiles == 4);
  CHECK(f.snap().hud.visibleCount == 2);
  CHECK(f.impl().overlayClouds().contains(f.impl().workspace().idForCanonicalPath(tower)));
  CHECK_FALSE(f.impl().overlayClouds().contains(hidden));
  CHECK(f.frame().clouds.size() == 2);
}

TEST_CASE("a pending viewport folder drop respects a later switch to Single", "[workspace][interaction-review]") {
  ShownCloud f;
  TempDir results;
  writeTestCloud(results.path() / "wire.pcd", gridCloud(kHere, 3, 3, 1.0));
  const auto active = f.snap().hud.selected;
  REQUIRE(f.engine->addFolder(results.path().string().c_str(), true) == OpenResult::Opened);
  REQUIRE(f.snap().scanning);
  REQUIRE(f.snap().mode == DisplayMode::Overlay);
  REQUIRE(f.key(Key::O));
  REQUIRE(f.snap().mode == DisplayMode::Single);
  const bool refresh = GENERATE(false, true);
  if (refresh) f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().mode == DisplayMode::Single);
  CHECK(f.snap().totalFiles == 2);
  CHECK(f.snap().hud.selected == active);
  CHECK(f.frame().clouds.size() == 1);
}

TEST_CASE("Added Files watch both a dropped symlink and its target", "[workspace][interaction-review]") {
  ShownCloud f;
  TempDir links;
  TempDir outputs;
  const auto target = outputs.file("wire.pcd");
  const auto link = links.file("result.pcd");
  writeTestCloud(target, gridCloud(kHere, 3, 3, 1.0));
  std::filesystem::create_symlink(target, link);
  REQUIRE(f.engine->addFile(link.string().c_str(), true) == OpenResult::Opened);
  f.pump();
  const auto added = f.impl().workspace().idForCanonicalPath(target);
  REQUIRE(f.impl().overlayClouds().at(added).pointCount == 9);
  const auto watched = f.snap().watchedFolders;
  CHECK(std::find(watched.begin(), watched.end(), links.path().string()) != watched.end());
  const auto targetParent = std::filesystem::canonical(outputs.path()).string();
  REQUIRE(std::find(watched.begin(), watched.end(), targetParent) != watched.end());
  auto refresh = [&] {
    f.engine->notifyFolderChanged();
    f.clock.advance(0.31);
    f.engine->processPendingEvents();
    f.pump();
  };
  TempDir other;
  auto output = target;
  SECTION("in-place update") {
    CHECK(f.impl().workspace().idForCanonicalPath(link) == added);
  }
  SECTION("link replaced with a link to another directory") {
    output = other.file("next.pcd");
    writeTestCloud(output, gridCloud(kHere, 4, 4, 1.0));
    std::filesystem::remove(link);
    std::filesystem::create_symlink(output, link);
    SECTION("watch event") {
      refresh();
      CHECK(f.impl().workspace().idForCanonicalPath(link) == added);
    }
    SECTION("repeated drop before the watch event") {
      REQUIRE(f.engine->addFile(link.string().c_str(), true) == OpenResult::Opened);
      f.pump();
      CHECK(f.impl().workspace().fileCount() == 2);
    }
    const auto updated = f.snap().watchedFolders;
    const auto newParent = std::filesystem::canonical(other.path()).string();
    CHECK(std::find(updated.begin(), updated.end(), newParent) != updated.end());
    CHECK(std::find(updated.begin(), updated.end(), targetParent) == updated.end());
    CHECK(f.impl().workspace().idForCanonicalPath(target) == 0);
    CHECK(f.impl().workspace().idForCanonicalPath(output) == added);
    REQUIRE(f.impl().overlayClouds().at(added).pointCount == 16);
  }
  SECTION("two links swap targets during the same refresh") {
    const auto second = other.file("second.pcd");
    const auto secondLink = links.file("second.pcd");
    writeTestCloud(second, gridCloud(kHere, 4, 4, 1.0));
    std::filesystem::create_symlink(second, secondLink);
    REQUIRE(f.engine->addFile(secondLink.string().c_str(), true) == OpenResult::Opened);
    f.pump();
    const auto secondId = f.impl().workspace().idForCanonicalPath(second);
    std::filesystem::remove(link);
    std::filesystem::remove(secondLink);
    std::filesystem::create_symlink(second, link);
    std::filesystem::create_symlink(target, secondLink);
    refresh();
    REQUIRE(f.impl().workspace().fileCount() == 3);
    CHECK(f.impl().workspace().idForCanonicalPath(second) == added);
    CHECK(f.impl().workspace().idForCanonicalPath(target) == secondId);
    CHECK(f.impl().overlayClouds().at(added).pointCount == 16);
    CHECK(f.impl().overlayClouds().at(secondId).pointCount == 9);
    return;
  }
  SECTION("link now references an existing layer") {
    output = other.file("existing.pcd");
    writeTestCloud(output, gridCloud(kHere, 4, 4, 1.0));
    REQUIRE(f.engine->addFile(output.string().c_str(), true) == OpenResult::Opened);
    f.pump();
    const auto owner = f.impl().workspace().idForCanonicalPath(output);
    SECTION("both layers are visible") {
      REQUIRE(f.impl().overlayClouds().count(owner) == 1);
    }
    SECTION("a visible overlay points to a hidden layer") {
      f.engine->setVisible(owner, false);
      REQUIRE(f.impl().overlayClouds().count(owner) == 0);
    }
    SECTION("the link is the only visible layer") {
      f.engine->setVisible(owner, false);
      f.engine->setVisible(f.snap().hud.selected, false);
      f.pump();
      REQUIRE(f.snap().hud.displayed == added);
      SECTION("replacement fits only after releasing the outgoing layer") {
        f.engine->debugSetCacheEnabled(false);
        f.pump();
        REQUIRE_FALSE(f.impl().cache().contains(owner));
        const auto& header = f.impl().workspace().find(owner)->header;
        REQUIRE(header != nullptr);
        f.impl().setMemoryBudget(io::estimateDecodePeakBytes(*header, io::planDecode(*header)));
      }
      SECTION("replacement is cached") {
        REQUIRE(f.impl().cache().contains(owner));
      }
    }
    const bool activeLink = f.snap().hud.displayed == added;
    std::filesystem::remove(link);
    std::filesystem::create_symlink(output, link);
    refresh();
    CHECK(f.impl().workspace().fileCount() == 2);
    CHECK(f.impl().workspace().idForCanonicalPath(link) == owner);
    CHECK(f.impl().overlayClouds().count(added) == 0);
    if (activeLink) {
      CHECK(f.snap().hud.displayed == owner);
      CHECK(f.snap().hud.sourcePointCount == 16);
    } else {
      CHECK(f.impl().overlayClouds().at(owner).pointCount == 16);
    }
    return;
  }
  writeTestCloud(output, gridCloud(kHere, 5, 5, 1.0));
  refresh();
  CHECK(f.impl().overlayClouds().at(added).pointCount == 25);
}

TEST_CASE("Reload retries a cancelled single-file replacement", "[workspace][interaction-review]") {
  ViewFixture f;
  const auto path = f.file("only.pcd");
  writeTestCloud(path, gridCloud(kHere, 3, 3, 1.0));
  REQUIRE(f.engine->openFile(path.string().c_str()) == OpenResult::Opened);
  f.pump();
  const auto active = f.snap().hud.selected;
  const auto before = f.cam();
  writeTestCloud(path, gridCloud(kHere, 5, 5, 1.0));
  f.engine->perform(Action::ReloadFolder);
  REQUIRE(f.io.runNext());
  f.engine->processPendingEvents();
  REQUIRE(f.snap().hud.requested == active);
  f.engine->perform(Action::CancelLoad);
  f.pump();
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().hud.displayed == active);
  CHECK(f.snap().hud.sourcePointCount == 25);
  requireSameView(f.cam(), before);
}

TEST_CASE("Reload checks individually opened files without scanning their siblings", "[workspace][interaction-review]") {
  ViewFixture f;
  TempDir results;
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 3, 3, 1.0));
  writeTestCloud(f.file("sibling.pcd"), gridCloud(kHere, 4, 4, 1.0));
  REQUIRE(f.engine->openFile(f.file("a.pcd").string().c_str()) == OpenResult::Opened);
  f.pump();
  const auto active = f.snap().hud.selected;
  const auto path = results.path() / "wire.pcd";
  writeTestCloud(path, gridCloud(kHere, 3, 3, 1.0));
  SECTION("with an extra folder") {
    REQUIRE(f.engine->addFolder(results.path().string().c_str(), false) == OpenResult::Opened);
  }
  SECTION("with an extra file") {
    REQUIRE(f.engine->addFile(path.string().c_str(), false) == OpenResult::Opened);
  }
  f.pump();
  writeTestCloud(f.file("a.pcd"), gridCloud(kHere, 5, 5, 1.0));
  writeTestCloud(path, gridCloud(kHere, 6, 6, 1.0));
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.snap().totalFiles == 2);
  CHECK(f.snap().hud.selected == active);
  CHECK(f.snap().hud.sourcePointCount == 25);
  CHECK(f.engine->fileRows().back().pointCount == 36);
}

TEST_CASE("viewport drop of external cloud preserves active cloud, manual Picked pivot, and camera after async load",
          "[engine][workspace][overlay]") {
  ViewFixture f;
  const std::filesystem::path rawDir = f.dir.path() / "raw";
  const std::filesystem::path extDir = f.dir.path() / "results";
  std::filesystem::create_directories(rawDir);
  std::filesystem::create_directories(extDir);
  writeTestCloud(rawDir / "a.pcd", gridCloud(kHere, 11, 11, 1.0));
  writeTestCloud(rawDir / "b.pcd", gridCloud(kHere + Vec3d{10.0, 0.0, 0.0}, 11, 11, 1.0));
  writeTestCloud(extDir / "c.pcd", gridCloud(kHere + Vec3d{2.0, 0.0, 0.0}, 11, 11, 1.0));
  writeTestCloud(extDir / "far.pcd", gridCloud(kHere + Vec3d{5000.0, 0.0, 0.0}, 11, 11, 1.0));

  REQUIRE(f.engine->openFolder(rawDir.string().c_str()) == OpenResult::Opened);
  f.pump();
  const FileId idA = f.idOf("a.pcd");
  REQUIRE(idA != 0);
  REQUIRE(f.snap().hud.displayed == idA);

  // Set a manual Picked pivot and zoomed camera on A.
  const Vec3d manualPivot = kHere + Vec3d{1.5, -2.0, 0.5};
  f.impl().mutableCamera().pivotWorld = manualPivot;
  f.impl().mutableCamera().pivotSource = PivotSource::Picked;
  f.impl().mutableCamera().eyeWorld = manualPivot + Vec3d{0.0, -6.0, 2.5};
  const CameraState camBefore = f.cam();

  // Drop external C onto the 3D viewport.
  REQUIRE(f.engine->addFile((extDir / "c.pcd").string().c_str(), /*overlayInViewport=*/true) == OpenResult::Opened);
  f.pump();

  FileId idC = 0;
  for (const FileRow& r : f.engine->fileRows()) {
    if (r.name == "c.pcd") idC = r.id;
  }
  REQUIRE(idC != 0);
  CHECK(f.snap().mode == DisplayMode::Overlay);
  CHECK(f.snap().hud.displayed == idA);
  CHECK(f.cam().pivotSource == PivotSource::Picked);
  CHECK(f.cam().pivotWorld.x == manualPivot.x);
  CHECK(f.cam().pivotWorld.y == manualPivot.y);
  CHECK(f.cam().pivotWorld.z == manualPivot.z);
  requireSameView(f.cam(), camBefore);

  // External cloud outside the current view raises toast without moving camera or pivot.
  REQUIRE(f.engine->addFile((extDir / "far.pcd").string().c_str(), /*overlayInViewport=*/true) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().hud.displayed == idA);
  CHECK(f.cam().pivotSource == PivotSource::Picked);
  requireSameView(f.cam(), camBefore);
  CHECK(f.snap().hud.toast.kind == ToastKind::AddedOutsideView);

  // User explicitly clicks C: C becomes active, camera stays, pivot updates to C's robust center.
  f.engine->selectFile(idC, false);
  f.pump();
  CHECK(f.snap().hud.displayed == idC);
  requireSameView(f.cam(), camBefore);
  CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
  CHECK(f.cam().pivotWorld.x == Approx(kHere.x + 2.0).margin(1e-6));

  // Missing file drop does not disturb workspace or camera.
  CHECK(f.engine->addFile((extDir / "missing.pcd").string().c_str(), true) == OpenResult::NotFound);
  CHECK(f.snap().hud.displayed == idC);
  requireSameView(f.cam(), camBefore);
}
