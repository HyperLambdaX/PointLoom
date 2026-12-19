// Camera math (SPEC 8.7, SPEC 10 camera math). All in double.

#include <catch_amalgamated.hpp>
#include <cmath>

#include "pointloom/camera/Camera.hpp"

using namespace pointloom;
using Catch::Approx;

namespace {

Viewport makeViewport(double w = 1600.0, double h = 1000.0) {
  Viewport v;
  v.widthPx = w;
  v.heightPx = h;
  v.backingScale = 2.0;
  return v;
}

/// A camera at UTM-scale coordinates whose pivot is deliberately NOT at the
/// screen centre (the pivot sits right of and below the view direction).
CameraState offCenterCamera() {
  CameraState cam;
  cam.eyeWorld = {500000.0, 3500000.0, 120.0};
  cam.yaw = degToRad(30.0);
  cam.pitch = degToRad(-25.0);
  const Vec3d f = camera::forward(cam);
  cam.pivotWorld = cam.eyeWorld + f * 80.0 + camera::right(cam) * 12.0 - camera::up(cam) * 7.0;
  cam.pivotSource = PivotSource::Picked;
  return cam;
}

void requireNear(Vec3d a, Vec3d b, double eps) {
  REQUIRE(a.x == Approx(b.x).margin(eps));
  REQUIRE(a.y == Approx(b.y).margin(eps));
  REQUIRE(a.z == Approx(b.z).margin(eps));
}

}  // namespace

TEST_CASE("camera basis is orthonormal and Z-up without roll", "[camera]") {
  CameraState cam;
  for (double yaw : {-170.0, -45.0, 0.0, 60.0, 135.0}) {
    for (double pitch : {-80.0, -35.0, 0.0, 40.0}) {
      cam.yaw = degToRad(yaw);
      cam.pitch = degToRad(pitch);
      const Vec3d f = camera::forward(cam), r = camera::right(cam), u = camera::up(cam);
      REQUIRE(length(f) == Approx(1.0));
      REQUIRE(length(r) == Approx(1.0));
      REQUIRE(length(u) == Approx(1.0));
      REQUIRE(dot(f, r) == Approx(0.0).margin(1e-12));
      REQUIRE(dot(f, u) == Approx(0.0).margin(1e-12));
      REQUIRE(r.z == Approx(0.0).margin(1e-15));  // no roll
      REQUIRE(u.z > 0.0);                         // up points up
    }
  }
}

TEST_CASE("project maps the view direction to the screen centre", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const ScreenPoint s = camera::project(cam, vp, cam.eyeWorld + camera::forward(cam) * 50.0);
  REQUIRE(s.inFront);
  REQUIRE(s.x == Approx(800.0).margin(1e-6));
  REQUIRE(s.y == Approx(500.0).margin(1e-6));
  REQUIRE(s.depth == Approx(50.0));

  const ScreenPoint behind = camera::project(cam, vp, cam.eyeWorld - camera::forward(cam) * 5.0);
  REQUIRE_FALSE(behind.inFront);
  REQUIRE_FALSE(camera::isInFrustum(cam, vp, cam.eyeWorld - camera::forward(cam) * 5.0));
}

TEST_CASE("a full 360 degree yaw orbit returns the camera to its start", "[camera]") {
  CameraState cam = offCenterCamera();
  const CameraState start = cam;
  for (int i = 0; i < 72; ++i) camera::rotate(cam, degToRad(5.0), 0.0);
  requireNear(cam.eyeWorld, start.eyeWorld, 1e-6);
  REQUIRE(std::remainder(cam.yaw - start.yaw, 2.0 * kPi) == Approx(0.0).margin(1e-9));
  REQUIRE(cam.pitch == Approx(start.pitch));
}

TEST_CASE("rotation keeps an off-centre pivot fixed on screen", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const ScreenPoint before = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(std::fabs(before.x - 800.0) > 50.0);  // really off-centre

  camera::rotate(cam, degToRad(37.0), degToRad(-12.0));
  camera::rotate(cam, degToRad(-80.0), degToRad(20.0));
  const ScreenPoint after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x == Approx(before.x).margin(1e-6));
  REQUIRE(after.y == Approx(before.y).margin(1e-6));
  REQUIRE(after.depth == Approx(before.depth).epsilon(1e-9));
}

TEST_CASE("pitch is clamped and only the allowed part is applied", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  cam.pitch = degToRad(-80.0);
  const ScreenPoint before = camera::project(cam, vp, cam.pivotWorld);

  camera::rotate(cam, 0.0, degToRad(-30.0));  // would reach -110 deg
  REQUIRE(cam.pitch == Approx(-camera::kMaxPitch));
  // Applying only the allowed part keeps the pivot fixed on screen as well.
  const ScreenPoint after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x == Approx(before.x).margin(1e-6));
  REQUIRE(after.y == Approx(before.y).margin(1e-6));

  camera::rotate(cam, 0.0, degToRad(400.0));
  REQUIRE(cam.pitch == Approx(camera::kMaxPitch));
}

TEST_CASE("pan moves only the camera; the pivot follows the cursor exactly", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const Vec3d pivotBefore = cam.pivotWorld;
  const ScreenPoint before = camera::project(cam, vp, cam.pivotWorld);

  camera::pan(cam, vp, 123.0, -45.0, 10.0);

  REQUIRE(cam.pivotWorld.x == pivotBefore.x);  // bit-identical
  REQUIRE(cam.pivotWorld.y == pivotBefore.y);
  REQUIRE(cam.pivotWorld.z == pivotBefore.z);
  REQUIRE(cam.pivotSource == PivotSource::Picked);
  const ScreenPoint after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x - before.x == Approx(123.0).margin(1e-6));
  REQUIRE(after.y - before.y == Approx(-45.0).margin(1e-6));
  REQUIRE(after.depth == Approx(before.depth).epsilon(1e-12));
}

TEST_CASE("pan uses the fallback depth when the pivot is behind the camera", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  cam.pivotWorld = cam.eyeWorld - camera::forward(cam) * 20.0;  // behind
  const Vec3d eyeBefore = cam.eyeWorld;
  camera::pan(cam, vp, 100.0, 0.0, 50.0);
  const double expectedShift = 100.0 * 2.0 * 50.0 * std::tan(cam.fovY * 0.5) / vp.heightPx;
  REQUIRE(length(cam.eyeWorld - eyeBefore) == Approx(expectedShift));
}

TEST_CASE("zoom keeps the pivot fixed on screen and scales the distance", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const ScreenPoint before = camera::project(cam, vp, cam.pivotWorld);
  const double d0 = length(cam.pivotWorld - cam.eyeWorld);

  camera::zoom(cam, 0.5, 0.01);
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) == Approx(d0 * 0.5));
  ScreenPoint after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x == Approx(before.x).margin(1e-6));
  REQUIRE(after.y == Approx(before.y).margin(1e-6));

  camera::zoom(cam, 3.0, 0.01);
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) == Approx(d0 * 1.5));
  after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x == Approx(before.x).margin(1e-6));
}

TEST_CASE("zooming past the lower limit pushes forward instead of getting stuck", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const double minDistance = 2.0;
  for (int i = 0; i < 40; ++i) camera::zoom(cam, 0.7, minDistance);
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) == Approx(minDistance));

  const Vec3d eyeBefore = cam.eyeWorld;
  const ScreenPoint pivotScreen = camera::project(cam, vp, cam.pivotWorld);
  camera::zoom(cam, 0.7, minDistance);
  REQUIRE(length(cam.eyeWorld - eyeBefore) == Approx(minDistance * 0.3));  // moved forward
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) == Approx(minDistance));    // kept the limit
  REQUIRE(cam.pivotSource == PivotSource::ScreenCenter);
  const ScreenPoint after = camera::project(cam, vp, cam.pivotWorld);
  REQUIRE(after.x == Approx(pivotScreen.x).margin(1e-6));
  REQUIRE(after.y == Approx(pivotScreen.y).margin(1e-6));
}

TEST_CASE("changing the pivot while keeping the view leaves the view matrix identical", "[camera]") {
  CameraState cam = offCenterCamera();
  const Mat3d rotBefore = camera::viewRotation(cam);
  const Vec3d eyeBefore = cam.eyeWorld;
  camera::setPivotKeepView(cam, {500100.0, 3500050.0, 40.0}, PivotSource::Picked);
  const Mat3d rotAfter = camera::viewRotation(cam);
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) REQUIRE(rotAfter.m[r][c] == rotBefore.m[r][c]);
  }
  REQUIRE(cam.eyeWorld.x == eyeBefore.x);
  REQUIRE(cam.eyeWorld.y == eyeBefore.y);
  REQUIRE(cam.eyeWorld.z == eyeBefore.z);
  REQUIRE(cam.pivotSource == PivotSource::Picked);
}

TEST_CASE("fit distance accounts for both fields of view", "[camera]") {
  const double fovY = degToRad(45.0);
  // Wide viewport: the vertical FOV is the limiting one.
  REQUIRE(camera::fitDistance(fovY, 2.0, 10.0) == Approx(1.2 * 10.0 / std::sin(fovY / 2)));
  // Tall viewport: the horizontal FOV is narrower and limits the fit.
  const double halfX = std::atan(std::tan(fovY / 2) * 0.5);
  REQUIRE(camera::fitDistance(fovY, 0.5, 10.0) == Approx(1.2 * 10.0 / std::sin(halfX)));
}

TEST_CASE("fitBounds keeps the orientation and frames the whole box", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const double yaw = cam.yaw, pitch = cam.pitch;
  const Bounds3d box = Bounds3d::fromMinMax({500000, 3500000, 40}, {500400, 3500086, 92});
  REQUIRE(camera::fitBounds(cam, vp, box, PivotSource::ActiveCenter));
  REQUIRE(cam.yaw == yaw);
  REQUIRE(cam.pitch == pitch);
  requireNear(cam.pivotWorld, box.center(), 1e-9);
  REQUIRE(cam.pivotSource == PivotSource::ActiveCenter);
  const double expected = camera::fitDistance(cam.fovY, vp.aspect(), box.halfDiagonal());
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) == Approx(expected));
  // Every corner is on screen.
  for (int i = 0; i < 8; ++i) {
    const Vec3d corner{(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                       (i & 4) ? box.max.z : box.min.z};
    REQUIRE(camera::isInFrustum(cam, vp, corner));
  }
}

TEST_CASE("fitting a single point uses the 1 m minimum radius", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  Bounds3d single;
  single.extend({500010.0, 3500020.0, 33.0});
  REQUIRE(camera::fitBounds(cam, vp, single, PivotSource::ActiveCenter));
  REQUIRE(length(cam.pivotWorld - cam.eyeWorld) ==
          Approx(camera::fitDistance(cam.fovY, vp.aspect(), camera::kMinFitRadius)));
}

TEST_CASE("fitting empty bounds leaves the camera unchanged", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam = offCenterCamera();
  const CameraState before = cam;
  REQUIRE_FALSE(camera::fitBounds(cam, vp, Bounds3d{}, PivotSource::ActiveCenter));
  REQUIRE(cam.eyeWorld.x == before.eyeWorld.x);
  REQUIRE(cam.pivotWorld.y == before.pivotWorld.y);
  REQUIRE(cam.pivotSource == before.pivotSource);
}

TEST_CASE("reset lays the principal direction horizontally on screen", "[camera]") {
  const Viewport vp = makeViewport();
  for (double axisDeg : {0.0, 30.0, 45.0, 120.0, 179.0}) {
    CameraState cam = offCenterCamera();
    const double axis = degToRad(axisDeg);
    camera::resetOrientation(cam, axis, Bounds3d{});
    REQUIRE(cam.pitch == Approx(camera::kDefaultPitch));
    // Two points along the principal axis project to the same screen row.
    const Vec3d c = cam.eyeWorld + camera::forward(cam) * 200.0;
    const Vec3d dir{std::cos(axis), std::sin(axis), 0.0};
    const ScreenPoint a = camera::project(cam, vp, c - dir * 50.0);
    const ScreenPoint b = camera::project(cam, vp, c + dir * 50.0);
    REQUIRE(a.y == Approx(b.y).margin(1e-6));
    REQUIRE(std::fabs(a.x - b.x) > 100.0);
  }
}

TEST_CASE("reset falls back to the longer XY side without a principal direction", "[camera]") {
  CameraState cam;
  const Bounds3d wideX = Bounds3d::fromMinMax({0, 0, 0}, {300, 40, 10});
  camera::resetOrientation(cam, std::nullopt, wideX);
  REQUIRE(camera::right(cam).x == Approx(1.0).margin(1e-12));

  const Bounds3d tallY = Bounds3d::fromMinMax({0, 0, 0}, {40, 300, 10});
  camera::resetOrientation(cam, std::nullopt, tallY);
  REQUIRE(std::fabs(camera::right(cam).y) == Approx(1.0).margin(1e-12));
}

TEST_CASE("minimum zoom distance is max(1 cm, radius / 1000)", "[camera]") {
  REQUIRE(camera::minZoomDistance(0.0) == Approx(0.01));
  REQUIRE(camera::minZoomDistance(5.0) == Approx(0.01));
  REQUIRE(camera::minZoomDistance(500.0) == Approx(0.5));
}

TEST_CASE("projection is reverse-Z with an infinite far plane", "[camera]") {
  const Viewport vp = makeViewport();
  CameraState cam;
  const Mat4d p = camera::projection(cam, vp);
  auto depthAt = [&](double distance) {
    // View-space point straight ahead: (0, 0, -distance, 1).
    const double z = p.m[2][2] * -distance + p.m[2][3];
    const double w = p.m[3][2] * -distance + p.m[3][3];
    return z / w;
  };
  REQUIRE(depthAt(camera::kNearPlane) == Approx(1.0));
  REQUIRE(depthAt(1.0) == Approx(camera::kNearPlane));
  REQUIRE(depthAt(1e9) == Approx(0.0).margin(1e-10));
  REQUIRE(depthAt(10.0) > depthAt(20.0));  // nearer is larger (compare with "greater")
}

TEST_CASE("Trackball rotation keeps pivot screen-fixed and drags upper-half top-down ground rightward", "[camera][trackball]") {
  CameraState cam;
  cam.pivotWorld = Vec3d{0.0, 0.0, 0.0};
  cam.yaw = degToRad(90.0);
  cam.pitch = degToRad(-80.0);
  const double dist = 100.0;
  cam.eyeWorld = cam.pivotWorld - camera::forward(cam) * dist;

  const Viewport vp{800.0, 600.0, 1.0};
  const ScreenPoint pivotBefore = camera::project(cam, vp, cam.pivotWorld);

  // Pick a ground point projecting into the upper half of the viewport.
  const Vec3d upperGround{0.0, 15.0, 0.0};
  const ScreenPoint ptBefore = camera::project(cam, vp, upperGround);
  REQUIRE(ptBefore.inFront);
  REQUIRE(ptBefore.y < vp.heightPx * 0.5);

  // Drag right by 20 px in the upper half of the viewport.
  camera::rotateTrackball(cam, vp, 400.0, 200.0, 420.0, 200.0, 1.0);
  CHECK(cam.freeOrientation);

  // Pivot stays at the exact same screen pixel (ADR-009).
  const ScreenPoint pivotAfter = camera::project(cam, vp, cam.pivotWorld);
  CHECK(pivotAfter.x == Approx(pivotBefore.x).margin(1e-6));
  CHECK(pivotAfter.y == Approx(pivotBefore.y).margin(1e-6));
  CHECK(length(cam.eyeWorld - cam.pivotWorld) == Approx(dist).margin(1e-9));

  // Upper-half ground point moves rightward (+x) with the cursor!
  const ScreenPoint ptAfter = camera::project(cam, vp, upperGround);
  CHECK(ptAfter.x > ptBefore.x);

  // World-Z arrow rotation orbits around world Z even in free orientation.
  const double zBefore = cam.eyeWorld.z;
  camera::rotateWorldZ(cam, degToRad(15.0));
  CHECK(cam.eyeWorld.z == Approx(zBefore).margin(1e-9));
  CHECK(length(cam.eyeWorld - cam.pivotWorld) == Approx(dist).margin(1e-9));

  // Switching to Turntable levels roll while preserving eye, zoom distance and pivot.
  const Vec3d eyeBeforeSync = cam.eyeWorld;
  const Vec3d pivotBeforeSync = cam.pivotWorld;
  camera::syncToTurntable(cam);
  CHECK_FALSE(cam.freeOrientation);
  CHECK(cam.eyeWorld.x == Approx(eyeBeforeSync.x));
  CHECK(cam.eyeWorld.y == Approx(eyeBeforeSync.y));
  CHECK(cam.eyeWorld.z == Approx(eyeBeforeSync.z));
  CHECK(cam.pivotWorld.x == Approx(pivotBeforeSync.x));
  CHECK(cam.pivotWorld.y == Approx(pivotBeforeSync.y));
  CHECK(cam.pivotWorld.z == Approx(pivotBeforeSync.z));
}

TEST_CASE("pan follows cursor (+40, -20) px in Turntable and rolled Trackball at 1x and 2x",
          "[camera][pan]") {
  for (double scale : {1.0, 2.0}) {
    const Viewport vp{1200.0 * scale, 800.0 * scale, scale};
    for (bool rolledTrackball : {false, true}) {
      CameraState cam;
      cam.pivotWorld = Vec3d{100.0, 200.0, 50.0};
      cam.eyeWorld = cam.pivotWorld + Vec3d{0.0, -30.0, 12.0};
      cam.yaw = degToRad(90.0);
      cam.pitch = degToRad(-20.0);
      if (rolledTrackball) {
        // Rotate into a rolled Trackball orientation.
        camera::rotateTrackball(cam, vp, vp.widthPx * 0.25, vp.heightPx * 0.2,
                                vp.widthPx * 0.75, vp.heightPx * 0.35);
        camera::rotateTrackball(cam, vp, vp.widthPx * 0.6, vp.heightPx * 0.75,
                                vp.widthPx * 0.3, vp.heightPx * 0.25);
        REQUIRE(cam.freeOrientation);
      }
      // Pick a reference point at the exact depth of the pivot.
      const Vec3d refWorld = cam.pivotWorld + camera::right(cam) * 3.0 + camera::up(cam) * 2.0;
      const Vec3d pivotBefore = cam.pivotWorld;
      const ScreenPoint before = camera::project(cam, vp, refWorld);
      REQUIRE(before.inFront);

      camera::pan(cam, vp, 40.0, -20.0, 30.0);

      const ScreenPoint after = camera::project(cam, vp, refWorld);
      REQUIRE(after.inFront);
      CHECK(after.x - before.x == Approx(40.0).margin(0.05));
      CHECK(after.y - before.y == Approx(-20.0).margin(0.05));
      CHECK(cam.pivotWorld.x == pivotBefore.x);
      CHECK(cam.pivotWorld.y == pivotBefore.y);
      CHECK(cam.pivotWorld.z == pivotBefore.z);
    }
  }
}
