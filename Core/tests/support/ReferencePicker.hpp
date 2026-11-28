#pragma once

// CPU stand-in for a GPU backend's pick pass (SPEC 7.3), for tests without a
// GPU: renders the global pick ids of the window around each pick request in
// a render snapshot, with the same float math as the vertex shader, square or
// round point sprites and a reverse-Z depth test.

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/backend/RenderScene.hpp"
#include "pointloom/data/PointLayout.hpp"

namespace pointloom::test {

struct ProjectedPoint {
  float x = 0.0f;  // framebuffer pixels, origin top-left
  float y = 0.0f;
  float depth = 0.0f;  // reverse-Z: larger is nearer
  bool visible = false;
};

/// Mirrors the vertex shader: clip = projection * (viewRotation * (local + originRel), 1).
inline ProjectedPoint projectLikeShader(const RenderSceneSnapshot& snap, const DrawCloud& cloud,
                                        const PackedPosition& local) {
  const float rel[3] = {local.x + cloud.originRel[0], local.y + cloud.originRel[1], local.z + cloud.originRel[2]};
  float view[3];
  for (int r = 0; r < 3; ++r) {
    view[r] = snap.viewRotation.m[0 * 4 + r] * rel[0] + snap.viewRotation.m[1 * 4 + r] * rel[1] +
              snap.viewRotation.m[2 * 4 + r] * rel[2];
  }
  float clip[4];
  for (int r = 0; r < 4; ++r) {
    clip[r] = snap.projection.m[0 * 4 + r] * view[0] + snap.projection.m[1 * 4 + r] * view[1] +
              snap.projection.m[2 * 4 + r] * view[2] + snap.projection.m[3 * 4 + r];
  }
  ProjectedPoint p;
  if (!(clip[3] > 0.0f)) return p;
  const float ndcX = clip[0] / clip[3], ndcY = clip[1] / clip[3], ndcZ = clip[2] / clip[3];
  if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f || ndcZ < 0.0f || ndcZ > 1.0f) return p;
  p.x = (ndcX + 1.0f) * 0.5f * static_cast<float>(snap.viewportWidthPx);
  p.y = (1.0f - ndcY) * 0.5f * static_cast<float>(snap.viewportHeightPx);
  p.depth = ndcZ;
  p.visible = true;
  return p;
}

/// Renders the pick window of `request`. `positionsOf` returns the CPU view
/// of a positions allocation.
inline PickReadback renderPickWindow(const RenderSceneSnapshot& snap, const PickRequest& request,
                                     const std::function<const PackedPosition*(AllocationId)>& positionsOf) {
  PickReadback out;
  out.pickRequestId = request.pickRequestId;
  out.viewRequestId = request.viewRequestId;
  const auto half = static_cast<int64_t>(request.windowPx / 2);
  const int64_t x0 = std::max<int64_t>(0, static_cast<int64_t>(request.xPx) - half);
  const int64_t y0 = std::max<int64_t>(0, static_cast<int64_t>(request.yPx) - half);
  const int64_t x1 = std::min<int64_t>(snap.viewportWidthPx, static_cast<int64_t>(request.xPx) + half + 1);
  const int64_t y1 = std::min<int64_t>(snap.viewportHeightPx, static_cast<int64_t>(request.yPx) + half + 1);
  out.originXPx = static_cast<uint32_t>(x0);
  out.originYPx = static_cast<uint32_t>(y0);
  out.width = static_cast<uint32_t>(std::max<int64_t>(0, x1 - x0));
  out.height = static_cast<uint32_t>(std::max<int64_t>(0, y1 - y0));
  out.ids.assign(static_cast<size_t>(out.width) * out.height, 0u);
  std::vector<float> depth(out.ids.size(), 0.0f);  // cleared to 0 (far), test "greater"

  const float size = snap.pointSizePx;
  for (const DrawCloud& cloud : snap.clouds) {
    const PackedPosition* positions = positionsOf(cloud.positions);
    if (positions == nullptr) continue;
    for (uint64_t i = 0; i < cloud.pickPointCount; ++i) {
      const ProjectedPoint p = projectLikeShader(snap, cloud, positions[i]);
      if (!p.visible) continue;
      // Pixels whose centres fall inside the sprite (round: inside its circle).
      const auto px0 = static_cast<int64_t>(std::ceil(p.x - size * 0.5f - 0.5f));
      const auto px1 = static_cast<int64_t>(std::floor(p.x + size * 0.5f - 0.5f));
      const auto py0 = static_cast<int64_t>(std::ceil(p.y - size * 0.5f - 0.5f));
      const auto py1 = static_cast<int64_t>(std::floor(p.y + size * 0.5f - 0.5f));
      for (int64_t py = std::max(py0, y0); py <= std::min(py1, y1 - 1); ++py) {
        for (int64_t px = std::max(px0, x0); px <= std::min(px1, x1 - 1); ++px) {
          if (snap.roundPoints) {
            const float dx = static_cast<float>(px) + 0.5f - p.x, dy = static_cast<float>(py) + 0.5f - p.y;
            if (dx * dx + dy * dy > size * size * 0.25f) continue;
          }
          const size_t k = static_cast<size_t>((py - y0) * static_cast<int64_t>(out.width) + (px - x0));
          if (p.depth > depth[k]) {
            depth[k] = p.depth;
            out.ids[k] = cloud.pickIdBase + static_cast<uint32_t>(i);
          }
        }
      }
    }
  }
  return out;
}

}  // namespace pointloom::test
