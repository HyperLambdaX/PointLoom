#pragma once

// Small double-precision vector helpers for core-internal C++ code.
// Not part of the Swift-facing Facade.

#include <cmath>

#include "pointloom/Types.hpp"

namespace pointloom {

constexpr double kPi = 3.14159265358979323846;

constexpr double degToRad(double degrees) noexcept { return degrees * (kPi / 180.0); }
constexpr double radToDeg(double radians) noexcept { return radians * (180.0 / kPi); }

constexpr Vec3d operator+(Vec3d a, Vec3d b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3d operator-(Vec3d a, Vec3d b) noexcept { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3d operator-(Vec3d a) noexcept { return {-a.x, -a.y, -a.z}; }
constexpr Vec3d operator*(Vec3d a, double s) noexcept { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3d operator*(double s, Vec3d a) noexcept { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3d operator/(Vec3d a, double s) noexcept { return {a.x / s, a.y / s, a.z / s}; }

constexpr double dot(Vec3d a, Vec3d b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3d cross(Vec3d a, Vec3d b) noexcept {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double length(Vec3d a) noexcept { return std::sqrt(dot(a, a)); }
inline Vec3d normalize(Vec3d a) noexcept {
  const double len = length(a);
  return len > 0.0 ? a / len : Vec3d{};
}
inline bool isFinite(Vec3d a) noexcept {
  return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}

/// Rotates v around a unit axis by `angle` radians (right-hand rule, Rodrigues).
inline Vec3d rotateAroundAxis(Vec3d v, Vec3d unitAxis, double angle) noexcept {
  const double c = std::cos(angle);
  const double s = std::sin(angle);
  return v * c + cross(unitAxis, v) * s + unitAxis * (dot(unitAxis, v) * (1.0 - c));
}

/// Row-major 3x3 double matrix (used for exact camera math on the CPU).
struct Mat3d {
  double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
};

inline Vec3d operator*(const Mat3d& a, Vec3d v) noexcept {
  return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z,
          a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
          a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}

/// Row-major 4x4 double matrix.
struct Mat4d {
  double m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

}  // namespace pointloom
