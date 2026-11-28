#include "pointloom/data/Stats.hpp"

#include <algorithm>
#include <cmath>

#include "data/Random.hpp"

namespace pointloom {
namespace {

size_t quantileIndex(size_t count, double q) {
  const double clamped = std::clamp(q, 0.0, 1.0);
  return static_cast<size_t>(std::llround(clamped * static_cast<double>(count - 1)));
}

double quantile(std::vector<double>& values, double q) {
  if (values.empty()) return 0.0;
  const size_t k = quantileIndex(values.size(), q);
  std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(k), values.end());
  return values[k];
}

/// Both quantiles with one full partition: after the first nth_element every
/// element above the lower index is at least as large, so the upper quantile
/// lies in that part.
void quantilePair(std::vector<double>& values, double lowQ, double highQ, double& lo, double& hi) {
  const size_t kl = quantileIndex(values.size(), std::min(lowQ, highQ));
  const size_t kh = quantileIndex(values.size(), std::max(lowQ, highQ));
  const auto begin = values.begin();
  std::nth_element(begin, begin + static_cast<std::ptrdiff_t>(kl), values.end());
  lo = values[kl];
  if (kh > kl) std::nth_element(begin + static_cast<std::ptrdiff_t>(kl) + 1, begin + static_cast<std::ptrdiff_t>(kh), values.end());
  hi = values[kh];
}

}  // namespace

Vec3d medianOrigin(const double* xyz, size_t pointCount) {
  std::vector<double> xs, ys, zs;
  xs.reserve(pointCount);
  ys.reserve(pointCount);
  zs.reserve(pointCount);
  for (size_t i = 0; i < pointCount; ++i) {
    const double x = xyz[3 * i], y = xyz[3 * i + 1], z = xyz[3 * i + 2];
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
    xs.push_back(x);
    ys.push_back(y);
    zs.push_back(z);
  }
  if (xs.empty()) return {};
  return {quantile(xs, 0.5), quantile(ys, 0.5), quantile(zs, 0.5)};
}

double float32Spacing(double magnitude) noexcept {
  const double a = std::fabs(magnitude);
  if (a == 0.0 || !std::isfinite(a)) return 0.0;
  return std::ldexp(1.0, std::ilogb(a) - 23);
}

double float64Spacing(double magnitude) noexcept {
  const double a = std::fabs(magnitude);
  if (a == 0.0 || !std::isfinite(a)) return 0.0;
  return std::ldexp(1.0, std::ilogb(a) - 52);
}

std::optional<ValueRange> quantileRange(std::vector<double>& values, double lowQuantile, double highQuantile) {
  values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !std::isfinite(v); }),
               values.end());
  if (values.empty()) return std::nullopt;
  ValueRange r;
  quantilePair(values, lowQuantile, highQuantile, r.lo, r.hi);
  return r;
}

Bounds3d quantileBounds(const std::vector<Vec3d>& sample, double lowQuantile, double highQuantile) {
  Bounds3d out;
  if (sample.empty()) return out;
  std::vector<double> axis(sample.size());
  double lo[3], hi[3];
  for (int a = 0; a < 3; ++a) {
    for (size_t i = 0; i < sample.size(); ++i) {
      axis[i] = a == 0 ? sample[i].x : (a == 1 ? sample[i].y : sample[i].z);
    }
    quantilePair(axis, lowQuantile, highQuantile, lo[a], hi[a]);
  }
  out.min = {lo[0], lo[1], lo[2]};
  out.max = {hi[0], hi[1], hi[2]};
  return out;
}

std::optional<double> principalXYDirection(const std::vector<Vec3d>& sample, double minRatio) {
  if (sample.size() < 3) return std::nullopt;
  // Two-pass covariance; subtracting the mean first keeps UTM-sized values exact enough.
  double mx = 0.0, my = 0.0;
  for (const Vec3d& p : sample) {
    mx += p.x;
    my += p.y;
  }
  const double n = static_cast<double>(sample.size());
  mx /= n;
  my /= n;
  double cxx = 0.0, cyy = 0.0, cxy = 0.0;
  for (const Vec3d& p : sample) {
    const double dx = p.x - mx, dy = p.y - my;
    cxx += dx * dx;
    cyy += dy * dy;
    cxy += dx * dy;
  }
  cxx /= n;
  cyy /= n;
  cxy /= n;

  const double trace = cxx + cyy;
  const double diff = cxx - cyy;
  const double root = std::sqrt(diff * diff * 0.25 + cxy * cxy);
  const double l1 = trace * 0.5 + root;  // largest eigenvalue
  const double l2 = trace * 0.5 - root;
  if (!(l1 > 0.0)) return std::nullopt;
  if (l2 > 0.0 && l1 / l2 < minRatio) return std::nullopt;

  double angle = 0.5 * std::atan2(2.0 * cxy, diff);
  if (angle < 0.0) angle += kPi;
  if (angle >= kPi) angle -= kPi;
  return angle;
}

std::vector<uint64_t> sampleIndices(uint64_t count, uint64_t maxCount, uint64_t seed) {
  std::vector<uint64_t> out;
  if (count == 0 || maxCount == 0) return out;
  if (count <= maxCount) {
    out.resize(count);
    for (uint64_t i = 0; i < count; ++i) out[i] = i;
    return out;
  }
  // One random index per equal-width stratum: deterministic, covers the whole
  // range, and avoids aliasing with periodic scan patterns.
  out.resize(maxCount);
  SplitMix64 rng(seed);
  const double stride = static_cast<double>(count) / static_cast<double>(maxCount);
  for (uint64_t i = 0; i < maxCount; ++i) {
    const double begin = static_cast<double>(i) * stride;
    const auto idx = static_cast<uint64_t>(begin + rng.nextDouble() * stride);
    out[i] = std::min(idx, count - 1);
  }
  return out;
}

}  // namespace pointloom
