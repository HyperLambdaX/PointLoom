// render_bench: offscreen GPU timing for the point pipeline.
//   render_bench [pointCount=10000000] [width=2880] [height=1800] [frames=120] [pointSizePx=4]
// Prints GPU time per frame (p50 / p95). Used for docs/perf.md.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../tests/MetalTestSupport.hpp"
#include "data/SyntheticCloud.hpp"

using namespace pointloom;
using namespace pointloom::metal;

int main(int argc, char** argv) {
  const uint64_t points = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10'000'000;
  const uint32_t width = argc > 2 ? static_cast<uint32_t>(std::atoi(argv[2])) : 2880;
  const uint32_t height = argc > 3 ? static_cast<uint32_t>(std::atoi(argv[3])) : 1800;
  const int frames = argc > 4 ? std::atoi(argv[4]) : 120;
  const float pointSize = argc > 5 ? static_cast<float>(std::atof(argv[5])) : 4.0f;

  auto context = MetalContext::createDefault();
  if (!context) {
    std::fprintf(stderr, "no Metal device\n");
    return 1;
  }
  MetalAllocator allocator(context->device());
  MetalRenderer renderer(context->device());
  test::OffscreenTarget target(*context, width, height);

  SyntheticCloudSpec spec;
  spec.pointCount = points;
  const Allocation a = allocator.allocate(points * sizeof(PackedPosition), AllocationKind::Positions);
  const auto t0 = std::chrono::steady_clock::now();
  const auto stats = generateSyntheticCloud(spec, static_cast<PackedPosition*>(a.cpuPtr), nullptr);
  const double genMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!stats) return 1;

  CameraState cam;
  Viewport vp;
  vp.widthPx = width;
  vp.heightPx = height;
  camera::resetOrientation(cam, stats->principalYaw, stats->robustBounds);
  camera::fitBounds(cam, vp, stats->robustBounds, PivotSource::ActiveCenter);

  std::vector<double> gpuMs;
  for (int i = 0; i < frames + 5; ++i) {
    camera::rotate(cam, degToRad(1.0), 0.0);
    RenderSceneSnapshot snap = test::makeSnapshot(cam, vp, pointSize);
    snap.clouds = {test::makeCloud(a.id, points, stats->origin, cam,
                                   static_cast<float>(stats->robustBounds.min.z - stats->origin.z),
                                   static_cast<float>(stats->robustBounds.max.z - stats->origin.z))};
    const double ms = target.render(renderer, allocator, snap, nullptr);
    if (i >= 5) gpuMs.push_back(ms);  // skip warm-up frames
  }
  std::sort(gpuMs.begin(), gpuMs.end());
  auto pct = [&](double p) { return gpuMs[static_cast<size_t>(p * static_cast<double>(gpuMs.size() - 1))]; };
  std::printf("device: %s\n", context->device()->name()->utf8String());
  std::printf("points: %llu  viewport: %ux%u px  point size: %.1f px  frames: %d\n",
              static_cast<unsigned long long>(points), width, height, static_cast<double>(pointSize), frames);
  std::printf("synthetic generation + stats: %.1f ms\n", genMs);
  std::printf("GPU frame time: p50 %.2f ms  p95 %.2f ms  max %.2f ms\n", pct(0.5), pct(0.95), gpuMs.back());
  allocator.release(a.id);
  allocator.waitForAllFrames();
  return 0;
}
