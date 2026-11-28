#pragma once

// Which point a pick window selects (SPEC 7.3): the hit pixel nearest to the
// target; at equal distance, the point nearer to the camera. Kept in the core
// so the rule is tested without a GPU.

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

}  // namespace pointloom::render
