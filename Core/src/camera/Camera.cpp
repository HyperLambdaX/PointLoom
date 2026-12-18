#include "pointloom/camera/Camera.hpp"

#include <algorithm>
#include <cmath>

namespace pointloom::camera {
namespace {

double wrapAngle(double a) noexcept {
  // Maps to [-pi, pi).
  double r = std::fmod(a + kPi, 2.0 * kPi);
  if (r < 0.0) r += 2.0 * kPi;
  return r - kPi;
}

}  // namespace

Vec3d forward(double yaw, double pitch) noexcept {
  const double cp = std::cos(pitch);
  return {cp * std::cos(yaw), cp * std::sin(yaw), std::sin(pitch)};
}

namespace {

Quatd quatNormalize(Quatd q) noexcept {
  const double len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
  if (len <= 1e-15 || !std::isfinite(len)) return Quatd{};
  return Quatd{q.w / len, q.x / len, q.y / len, q.z / len};
}

Quatd quatMul(Quatd a, Quatd b) noexcept {
  return Quatd{
      a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
      a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
      a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
  };
}

Quatd quatFromAxisAngle(Vec3d axis, double angle) noexcept {
  const double len = length(axis);
  if (len <= 1e-15 || !std::isfinite(angle) || std::fabs(angle) <= 1e-15) return Quatd{};
  const Vec3d u = axis / len;
  const double half = angle * 0.5;
  const double s = std::sin(half);
  return Quatd{std::cos(half), u.x * s, u.y * s, u.z * s};
}

Vec3d quatRotate(Quatd q, Vec3d v) noexcept {
  const Vec3d qv{q.x, q.y, q.z};
  const Vec3d t = cross(qv, v) * 2.0;
  return v + t * q.w + cross(qv, t);
}

Quatd quatFromBasis(Vec3d r, Vec3d u, Vec3d back) noexcept {
  // Columns of rotation matrix R_c2w are (r, u, back).
  const double m00 = r.x, m01 = u.x, m02 = back.x;
  const double m10 = r.y, m11 = u.y, m12 = back.y;
  const double m20 = r.z, m21 = u.z, m22 = back.z;
  const double tr = m00 + m11 + m22;
  Quatd q;
  if (tr > 0.0) {
    const double s = std::sqrt(tr + 1.0) * 2.0;
    q.w = 0.25 * s;
    q.x = (m21 - m12) / s;
    q.y = (m02 - m20) / s;
    q.z = (m10 - m01) / s;
  } else if (m00 > m11 && m00 > m22) {
    const double s = std::sqrt(1.0 + m00 - m11 - m22) * 2.0;
    q.w = (m21 - m12) / s;
    q.x = 0.25 * s;
    q.y = (m01 + m10) / s;
    q.z = (m02 + m20) / s;
  } else if (m11 > m22) {
    const double s = std::sqrt(1.0 + m11 - m00 - m22) * 2.0;
    q.w = (m02 - m20) / s;
    q.x = (m01 + m10) / s;
    q.y = 0.25 * s;
    q.z = (m12 + m21) / s;
  } else {
    const double s = std::sqrt(1.0 + m22 - m00 - m11) * 2.0;
    q.w = (m10 - m01) / s;
    q.x = (m02 + m20) / s;
    q.y = (m12 + m21) / s;
    q.z = 0.25 * s;
  }
  return quatNormalize(q);
}

void updateEulerFromForward(CameraState& cam) noexcept {
  const Vec3d f = quatRotate(cam.orientation, Vec3d{0.0, 0.0, -1.0});
  const double z = std::clamp(f.z, -1.0, 1.0);
  cam.pitch = std::asin(z);
  const double horiz = std::hypot(f.x, f.y);
  if (horiz > 1e-9) cam.yaw = wrapAngle(std::atan2(f.y, f.x));
}

Vec3d projectToTrackball(double x, double y, const Viewport& vp) noexcept {
  const double r = std::max(1.0, 0.4 * std::min(vp.widthPx, vp.heightPx));
  const double nx = (x - vp.widthPx * 0.5) / r;
  const double ny = (vp.heightPx * 0.5 - y) / r;  // +Y up in view space
  const double d2 = nx * nx + ny * ny;
  // Smooth sphere-to-hyperbolic-sheet transition at d^2 = 0.5 (Holroyd/Shoemake).
  const double nz = (d2 <= 0.5) ? std::sqrt(1.0 - d2) : (0.5 / std::sqrt(d2));
  const Vec3d v{nx, ny, nz};
  const double len = length(v);
  return len > 1e-15 ? (v / len) : Vec3d{0.0, 0.0, 1.0};
}

}  // namespace

Vec3d forward(const CameraState& cam) noexcept {
  if (cam.freeOrientation) return quatRotate(cam.orientation, Vec3d{0.0, 0.0, -1.0});
  return forward(cam.yaw, cam.pitch);
}

Vec3d right(const CameraState& cam) noexcept {
  if (cam.freeOrientation) return quatRotate(cam.orientation, Vec3d{1.0, 0.0, 0.0});
  // normalize(forward x Z); independent of pitch because there is no roll.
  return {std::sin(cam.yaw), -std::cos(cam.yaw), 0.0};
}

Vec3d up(const CameraState& cam) noexcept {
  if (cam.freeOrientation) return quatRotate(cam.orientation, Vec3d{0.0, 1.0, 0.0});
  return cross(right(cam), forward(cam));
}

Mat3d viewRotation(const CameraState& cam) noexcept {
  const Vec3d r = right(cam);
  const Vec3d u = up(cam);
  const Vec3d f = forward(cam);
  Mat3d m;
  m.m[0][0] = r.x;  m.m[0][1] = r.y;  m.m[0][2] = r.z;
  m.m[1][0] = u.x;  m.m[1][1] = u.y;  m.m[1][2] = u.z;
  m.m[2][0] = -f.x; m.m[2][1] = -f.y; m.m[2][2] = -f.z;
  return m;
}

Mat4d projection(const CameraState& cam, const Viewport& viewport) noexcept {
  const double f = 1.0 / std::tan(cam.fovY * 0.5);
  Mat4d p;
  p.m[0][0] = f / viewport.aspect();
  p.m[1][1] = f;
  p.m[2][2] = 0.0;
  p.m[2][3] = kNearPlane;  // z_clip = near * w_view
  p.m[3][2] = -1.0;        // w_clip = -z_view (distance in front of the camera)
  p.m[3][3] = 0.0;
  return p;
}

ScreenPoint project(const CameraState& cam, const Viewport& viewport, Vec3d world) noexcept {
  const Vec3d v = viewRotation(cam) * (world - cam.eyeWorld);
  ScreenPoint out;
  out.depth = -v.z;
  out.inFront = out.depth > 0.0;
  if (!out.inFront || !viewport.valid()) return out;
  const double f = 1.0 / std::tan(cam.fovY * 0.5);
  const double ndcX = v.x * (f / viewport.aspect()) / out.depth;
  const double ndcY = v.y * f / out.depth;
  out.x = (ndcX + 1.0) * 0.5 * viewport.widthPx;
  out.y = (1.0 - ndcY) * 0.5 * viewport.heightPx;
  return out;
}

bool isInFrustum(const CameraState& cam, const Viewport& viewport, Vec3d world) noexcept {
  const ScreenPoint s = project(cam, viewport, world);
  if (!s.inFront || s.depth < kNearPlane) return false;
  return s.x >= 0.0 && s.x <= viewport.widthPx && s.y >= 0.0 && s.y <= viewport.heightPx;
}

void rotate(CameraState& cam, double dYaw, double dPitch) noexcept {
  if (cam.freeOrientation) syncToTurntable(cam);
  const double newPitch = std::clamp(cam.pitch + dPitch, -kMaxPitch, kMaxPitch);
  const double appliedPitch = newPitch - cam.pitch;

  Vec3d offset = cam.eyeWorld - cam.pivotWorld;
  offset = rotateAroundAxis(offset, right(cam), appliedPitch);
  offset = rotateAroundAxis(offset, Vec3d{0.0, 0.0, 1.0}, dYaw);

  cam.eyeWorld = cam.pivotWorld + offset;
  cam.pitch = newPitch;
  cam.yaw = wrapAngle(cam.yaw + dYaw);
}

void rotateWorldZ(CameraState& cam, double dYaw) noexcept {
  if (!std::isfinite(dYaw) || std::fabs(dYaw) <= 1e-15) return;
  Vec3d offset = cam.eyeWorld - cam.pivotWorld;
  offset = rotateAroundAxis(offset, Vec3d{0.0, 0.0, 1.0}, dYaw);
  cam.eyeWorld = cam.pivotWorld + offset;
  if (cam.freeOrientation) {
    const Quatd qz = quatFromAxisAngle(Vec3d{0.0, 0.0, 1.0}, dYaw);
    cam.orientation = quatNormalize(quatMul(qz, cam.orientation));
    updateEulerFromForward(cam);
  } else {
    cam.yaw = wrapAngle(cam.yaw + dYaw);
  }
}

void rotateTrackball(CameraState& cam, const Viewport& viewport,
                     double prevX, double prevY, double currX, double currY,
                     double sensitivity) noexcept {
  if (!viewport.valid() || !std::isfinite(sensitivity) || sensitivity <= 0.0) return;
  if (!cam.freeOrientation) {
    const Vec3d r = right(cam);
    const Vec3d u = up(cam);
    const Vec3d f = forward(cam);
    cam.orientation = quatFromBasis(r, u, Vec3d{-f.x, -f.y, -f.z});
    cam.freeOrientation = true;
  }
  const Vec3d v1 = projectToTrackball(prevX, prevY, viewport);
  const Vec3d v2 = projectToTrackball(currX, currY, viewport);
  const Vec3d axisCam = cross(v2, v1);  // inverse of scene rotation v1 -> v2
  const double sinAngle = length(axisCam);
  if (sinAngle <= 1e-12) return;
  const double cosAngle = std::clamp(dot(v1, v2), -1.0, 1.0);
  const double angle = std::atan2(sinAngle, cosAngle) * sensitivity;
  if (std::fabs(angle) <= 1e-15) return;

  const Vec3d axisWorld = quatRotate(cam.orientation, axisCam / sinAngle);
  const Quatd qDeltaWorld = quatFromAxisAngle(axisWorld, angle);
  cam.orientation = quatNormalize(quatMul(qDeltaWorld, cam.orientation));
  const Vec3d offset = cam.eyeWorld - cam.pivotWorld;
  cam.eyeWorld = cam.pivotWorld + quatRotate(qDeltaWorld, offset);
  updateEulerFromForward(cam);
}

void syncToTurntable(CameraState& cam) noexcept {
  if (!cam.freeOrientation) return;
  updateEulerFromForward(cam);
  const double rawPitch = cam.pitch;
  const double clampedPitch = std::clamp(rawPitch, -kMaxPitch, kMaxPitch);
  cam.pitch = clampedPitch;
  cam.freeOrientation = false;
  cam.orientation = Quatd{};
  const double deltaPitch = clampedPitch - rawPitch;
  if (std::fabs(deltaPitch) > 1e-12) {
    const Vec3d offset = cam.eyeWorld - cam.pivotWorld;
    cam.eyeWorld = cam.pivotWorld + rotateAroundAxis(offset, right(cam), deltaPitch);
  }
}

void pan(CameraState& cam, const Viewport& viewport, double dxPx, double dyPx,
         double fallbackDepth) noexcept {
  if (!viewport.valid()) return;
  double depth = dot(cam.pivotWorld - cam.eyeWorld, forward(cam));
  if (!std::isfinite(depth) || depth <= kNearPlane) depth = fallbackDepth;
  if (!std::isfinite(depth) || depth <= kNearPlane) return;

  const double worldPerPixel = 2.0 * depth * std::tan(cam.fovY * 0.5) / viewport.heightPx;
  // Grab-the-scene semantics: the scene (and the pivot) follow the cursor, so
  // the camera moves the opposite way.
  cam.eyeWorld = cam.eyeWorld - right(cam) * (dxPx * worldPerPixel) + up(cam) * (dyPx * worldPerPixel);
}

void zoom(CameraState& cam, double scale, double minDistance) noexcept {
  if (!std::isfinite(scale) || scale <= 0.0) return;
  const Vec3d toPivot = cam.pivotWorld - cam.eyeWorld;
  const double distance = length(toPivot);
  if (!std::isfinite(distance) || distance <= 0.0) return;
  const Vec3d dir = toPivot / distance;

  const double desired = distance * scale;
  if (scale >= 1.0 || desired >= minDistance) {
    cam.eyeWorld = cam.pivotWorld - dir * desired;
    return;
  }
  // Zooming in past the lower limit: push the camera and the pivot forward
  // together so zooming never gets stuck.
  const double travel = distance - desired;
  const double pivotTravel = std::max(0.0, travel - std::max(0.0, distance - minDistance));
  cam.eyeWorld = cam.eyeWorld + dir * travel;
  if (pivotTravel > 0.0) {
    cam.pivotWorld = cam.pivotWorld + dir * pivotTravel;
    cam.pivotSource = PivotSource::ScreenCenter;
  }
}

void setPivotKeepView(CameraState& cam, Vec3d pivot, PivotSource source) noexcept {
  cam.pivotWorld = pivot;
  cam.pivotSource = source;
}

double fitDistance(double fovY, double aspect, double radius, double margin) noexcept {
  const double halfY = fovY * 0.5;
  const double halfX = std::atan(std::tan(halfY) * aspect);
  const double half = std::min(halfY, halfX);
  return margin * radius / std::sin(half);
}

bool fitBounds(CameraState& cam, const Viewport& viewport, const Bounds3d& bounds,
               PivotSource source) noexcept {
  if (bounds.empty()) return false;
  const Vec3d center = bounds.center();
  const double radius = std::max(bounds.halfDiagonal(), kMinFitRadius);
  const double distance = fitDistance(cam.fovY, viewport.aspect(), radius);
  cam.eyeWorld = center - forward(cam) * distance;
  cam.pivotWorld = center;
  cam.pivotSource = source;
  return true;
}

double yawForHorizontalAxis(double axisAngle) noexcept {
  // The camera's right vector is (sin yaw, -cos yaw, 0); choosing
  // yaw = axis + 90 deg makes it equal to (cos axis, sin axis, 0).
  double axis = std::fmod(axisAngle, kPi);
  if (axis < 0.0) axis += kPi;
  return wrapAngle(axis + kPi * 0.5);
}

void resetOrientation(CameraState& cam, std::optional<double> principalYaw,
                      const Bounds3d& robustBounds) noexcept {
  double axis = 0.0;
  if (principalYaw) {
    axis = *principalYaw;
  } else if (!robustBounds.empty()) {
    const Vec3d size = robustBounds.size();
    axis = size.x >= size.y ? 0.0 : kPi * 0.5;
  }
  cam.freeOrientation = false;
  cam.orientation = Quatd{};
  cam.yaw = yawForHorizontalAxis(axis);
  cam.pitch = kDefaultPitch;
}

double minZoomDistance(double activeRadius) noexcept {
  return std::max(kMinZoomDistance, activeRadius / 1000.0);
}

Vec3d centeredEye(const CameraState& cam, Vec3d pivot) noexcept {
  const double distance = length(pivot - cam.eyeWorld);
  return pivot - forward(cam) * distance;
}

bool boundsOutsideFrustum(const CameraState& cam, const Viewport& viewport, const Bounds3d& bounds) noexcept {
  if (bounds.empty()) return true;
  const Mat3d r = viewRotation(cam);
  const double tanY = std::tan(cam.fovY * 0.5);
  const double tanX = tanY * viewport.aspect();
  Vec3d corners[8];
  for (int i = 0; i < 8; ++i) {
    const Vec3d c{(i & 1) ? bounds.max.x : bounds.min.x, (i & 2) ? bounds.max.y : bounds.min.y,
                  (i & 4) ? bounds.max.z : bounds.min.z};
    corners[i] = r * (c - cam.eyeWorld);  // view space: looking down -z
  }
  // Inward plane functions in view space; a point is inside when all are >= 0.
  auto allOutside = [&](auto&& plane) {
    for (const Vec3d& v : corners) {
      if (plane(v) >= 0.0) return false;
    }
    return true;
  };
  return allOutside([&](const Vec3d& v) { return -v.z - kNearPlane; }) ||  // near
         allOutside([&](const Vec3d& v) { return v.x - v.z * tanX; }) ||   // left:  x >= -d tanX
         allOutside([&](const Vec3d& v) { return -v.x - v.z * tanX; }) ||  // right: x <=  d tanX
         allOutside([&](const Vec3d& v) { return v.y - v.z * tanY; }) ||   // bottom
         allOutside([&](const Vec3d& v) { return -v.y - v.z * tanY; });    // top
}

SwitchFraming smartFraming(const CameraState& cam, const Viewport& viewport, const Bounds3d& shown,
                           const Bounds3d& next, double threshold) noexcept {
  if (next.empty()) return SwitchFraming::KeepView;
  if (shown.empty()) return SwitchFraming::DifferentArea;
  constexpr double kEpsilon = 1e-9;
  const double separation =
      length(next.center() - shown.center()) / std::max(shown.halfDiagonal() + next.halfDiagonal(), kEpsilon);
  if (separation > threshold) return SwitchFraming::DifferentArea;
  if (boundsOutsideFrustum(cam, viewport, next)) return SwitchFraming::OutOfView;
  return SwitchFraming::KeepView;
}

}  // namespace pointloom::camera
