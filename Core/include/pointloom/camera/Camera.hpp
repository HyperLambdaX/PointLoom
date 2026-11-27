#pragma once

// Camera pose and pivot, stored separately (ADR-009, SPEC 8.7).
//
// Conventions:
//  - World is Z-up. yaw = 0 looks along +X, yaw grows counter-clockwise seen
//    from above. pitch > 0 looks up, pitch < 0 looks down; no roll.
//  - View space: camera at the origin looking down -Z, +X right, +Y up.
//  - Screen space: pixels, origin at the top-left of the viewport, y down.
//  - All math in double. Poses are updated with closed-form formulas; matrices
//    are derived from (eye, yaw, pitch) every frame and never accumulated.

#include <optional>

#include "pointloom/Facade.hpp"
#include "pointloom/data/Bounds.hpp"
#include "pointloom/math/Vec.hpp"

namespace pointloom {

struct CameraState {
  Vec3d eyeWorld{0.0, -10.0, 5.0};
  double yaw = degToRad(90.0);
  double pitch = degToRad(-35.0);
  double fovY = degToRad(45.0);
  Vec3d pivotWorld;
  PivotSource pivotSource = PivotSource::None;
};

/// Viewport size in pixels (set through Engine::setViewport).
struct Viewport {
  double widthPx = 0.0;
  double heightPx = 0.0;
  double backingScale = 1.0;

  bool valid() const noexcept { return widthPx >= 1.0 && heightPx >= 1.0; }
  double aspect() const noexcept { return valid() ? widthPx / heightPx : 1.0; }
};

struct ScreenPoint {
  double x = 0.0;      // pixels from the left edge
  double y = 0.0;      // pixels from the top edge
  double depth = 0.0;  // distance along the view direction (> 0 is in front)
  bool inFront = false;
};

namespace camera {

constexpr double kMaxPitch = degToRad(89.0);
constexpr double kNearPlane = 0.01;          // metres; fixed (reverse-Z, SPEC 8.6)
constexpr double kFitMargin = 1.2;           // SPEC 8.7 Fit Active
constexpr double kMinFitRadius = 1.0;        // metres
constexpr double kDefaultPitch = degToRad(-35.0);
constexpr double kMinZoomDistance = 0.01;    // metres; see minZoomDistance()

Vec3d forward(double yaw, double pitch) noexcept;
Vec3d forward(const CameraState& cam) noexcept;
Vec3d right(const CameraState& cam) noexcept;
Vec3d up(const CameraState& cam) noexcept;

/// World -> view rotation (rows are right, up, -forward). No translation.
Mat3d viewRotation(const CameraState& cam) noexcept;

/// Reverse-Z perspective projection with an infinite far plane, depth in [0, 1]
/// (near plane maps to 1, infinity to 0).
Mat4d projection(const CameraState& cam, const Viewport& viewport) noexcept;

ScreenPoint project(const CameraState& cam, const Viewport& viewport, Vec3d world) noexcept;

/// True when the point is in front of the camera and inside the view frustum.
bool isInFrustum(const CameraState& cam, const Viewport& viewport, Vec3d world) noexcept;

/// Orbits the camera pose around the pivot: first `dPitch` around the axis
/// through the pivot along the camera's right vector, then `dYaw` around the
/// world Z axis through the pivot. The pitch is clamped to (-89, 89) degrees
/// and only the allowed part of `dPitch` is applied. The pivot's screen
/// position does not change.
void rotate(CameraState& cam, double dYaw, double dPitch) noexcept;

/// Moves only the camera within the screen plane so the pivot follows the
/// cursor by (dxPx, dyPx). The pivot's world position does not change. When
/// the pivot is behind the camera (or too close), `fallbackDepth` is used.
void pan(CameraState& cam, const Viewport& viewport, double dxPx, double dyPx,
         double fallbackDepth) noexcept;

/// Moves the camera along the camera->pivot line, scaling the distance by
/// `scale` (< 1 zooms in). When the distance would drop below `minDistance`
/// the camera and pivot move forward together, keeping `minDistance`
/// (the pivot source becomes ScreenCenter).
void zoom(CameraState& cam, double scale, double minDistance) noexcept;

/// Changes only the pivot; the pose (and therefore the image) is untouched.
void setPivotKeepView(CameraState& cam, Vec3d pivot, PivotSource source) noexcept;

/// Camera distance at which a sphere of `radius` fits the view with margin.
double fitDistance(double fovY, double aspect, double radius, double margin = kFitMargin) noexcept;

/// Keeps the orientation and places the camera so `bounds` fits the view; the
/// pivot moves to the bounds centre. Returns false (camera unchanged) when the
/// bounds are empty.
bool fitBounds(CameraState& cam, const Viewport& viewport, const Bounds3d& bounds,
               PivotSource source) noexcept;

/// Yaw that makes the XY direction `axisAngle` (radians) appear horizontal.
double yawForHorizontalAxis(double axisAngle) noexcept;

/// Default orientation used by Reset View: pitch -35 deg; yaw lays the principal
/// XY direction horizontally, or the longer XY side of `robustBounds` when there
/// is no clear principal direction.
void resetOrientation(CameraState& cam, std::optional<double> principalYaw,
                      const Bounds3d& robustBounds) noexcept;

/// Lower limit for zoom distance: max(1 cm, radius / 1000).
double minZoomDistance(double activeRadius) noexcept;

}  // namespace camera
}  // namespace pointloom
