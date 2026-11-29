#pragma once

// Which point a pick window selects (SPEC 7.3): the hit pixel nearest to the
// target; at equal distance, the point nearer to the camera. Kept in the core
// so the rule is tested without a GPU.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace pointloom::render {

struct PickHit {
  uint32_t id = 0;  // global pick id (never 0)
  int32_t xPx = 0;
  int32_t yPx = 0;
};

/// `ids` covers the window [originX, originX + width) x [originY, originY +
/// height), row-major, 0 = no point. `depthOf(id)` returns the view depth of
/// a pick id (smaller is nearer); it is only asked about candidates that tie.
template <class DepthOf>
std::optional<PickHit> selectPickHit(const std::vector<uint32_t>& ids, int32_t originX, int32_t originY,
                                     uint32_t width, uint32_t height, int32_t targetX, int32_t targetY,
                                     DepthOf&& depthOf) {
  if (ids.size() < static_cast<size_t>(width) * height) return std::nullopt;
  std::optional<PickHit> best;
  int64_t bestDistance = 0;
  double bestDepth = 0.0;
  bool bestDepthKnown = false;
  for (uint32_t row = 0; row < height; ++row) {
    for (uint32_t col = 0; col < width; ++col) {
      const uint32_t id = ids[static_cast<size_t>(row) * width + col];
      if (id == 0) continue;
      const int32_t x = originX + static_cast<int32_t>(col);
      const int32_t y = originY + static_cast<int32_t>(row);
      const int64_t dx = x - targetX, dy = y - targetY;
      const int64_t distance = dx * dx + dy * dy;
      if (best && distance > bestDistance) continue;
      if (best && distance == bestDistance) {
        if (id == best->id) continue;
        if (!bestDepthKnown) {
          bestDepth = depthOf(best->id);
          bestDepthKnown = true;
        }
        const double depth = depthOf(id);
        if (!(depth < bestDepth)) continue;
        best = PickHit{id, x, y};
        bestDepth = depth;
        continue;
      }
      best = PickHit{id, x, y};
      bestDistance = distance;
      bestDepthKnown = false;
    }
  }
  return best;
}

/// SPEC 8.7 levels 1 and 2 from one wide window: the hit nearest to the
/// target within the centred `innerPx` x `innerPx` window if there is one,
/// else within the whole window. The same result as rendering the small
/// window first and the wide one only after a miss, in one pass.
template <class DepthOf>
std::optional<PickHit> selectPickHitInnerFirst(const std::vector<uint32_t>& ids, int32_t originX, int32_t originY,
                                               uint32_t width, uint32_t height, int32_t targetX, int32_t targetY,
                                               uint32_t innerPx, DepthOf&& depthOf) {
  if (ids.size() < static_cast<size_t>(width) * height) return std::nullopt;
  const int32_t half = static_cast<int32_t>(innerPx / 2);
  const int32_t x0 = std::max(originX, targetX - half);
  const int32_t y0 = std::max(originY, targetY - half);
  const int32_t x1 = std::min(originX + static_cast<int32_t>(width), targetX - half + static_cast<int32_t>(innerPx));
  const int32_t y1 = std::min(originY + static_cast<int32_t>(height), targetY - half + static_cast<int32_t>(innerPx));
  if (x1 > x0 && y1 > y0) {
    const auto w = static_cast<uint32_t>(x1 - x0);
    const auto h = static_cast<uint32_t>(y1 - y0);
    std::vector<uint32_t> inner(static_cast<size_t>(w) * h);
    for (uint32_t row = 0; row < h; ++row) {
      for (uint32_t col = 0; col < w; ++col) {
        const size_t from = static_cast<size_t>(y0 - originY + static_cast<int32_t>(row)) * width +
                            static_cast<size_t>(x0 - originX + static_cast<int32_t>(col));
        inner[static_cast<size_t>(row) * w + col] = ids[from];
      }
    }
    if (auto hit = selectPickHit(inner, x0, y0, w, h, targetX, targetY, depthOf)) return hit;
  }
  return selectPickHit(ids, originX, originY, width, height, targetX, targetY, depthOf);
}

}  // namespace pointloom::render
