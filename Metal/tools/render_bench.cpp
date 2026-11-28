// render_bench: offscreen GPU timing for the point pipeline and the pick pass.
//   render_bench [pointCount=10000000] [width=2880] [height=1800] [frames=120] [pointSizePx=4]
//                [--mode height|intensity|rgb|label|cloud] [--square | --round] [--pick]
// Prints GPU time per frame (p50 / p95). Points larger than 3 px are round
// unless --square or --round says otherwise. --pick also times a 15 x 15
// pick pass over every point. Used for docs/perf.md.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../tests/MetalTestSupport.hpp"
#include "data/SyntheticCloud.hpp"

using namespace pointloom;
using namespace pointloom::metal;

namespace {

double percentile(std::vector<double> v, double p) {
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>(p * static_cast<double>(v.size() - 1))];
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> positional;
  std::string mode = "height";
  int forceRound = -1;  // -1: by size, 0: square, 1: round
  bool pick = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--mode" && i + 1 < argc) {
      mode = argv[++i];
    } else if (arg == "--square") {
      forceRound = 0;
    } else if (arg == "--round") {
      forceRound = 1;
    } else if (arg == "--pick") {
      pick = true;
    } else {
      positional.push_back(arg);
    }
  }
  auto arg = [&](size_t k, const char* fallback) { return k < positional.size() ? positional[k] : std::string(fallback); };
  const uint64_t points = std::strtoull(arg(0, "10000000").c_str(), nullptr, 10);
  const auto width = static_cast<uint32_t>(std::atoi(arg(1, "2880").c_str()));
  const auto height = static_cast<uint32_t>(std::atoi(arg(2, "1800").c_str()));
  const int frames = std::atoi(arg(3, "120").c_str());
  const auto pointSize = static_cast<float>(std::atof(arg(4, "4").c_str()));
  ColorMode colorMode = ColorMode::Height;
  if (mode == "intensity") colorMode = ColorMode::Intensity;
  else if (mode == "rgb") colorMode = ColorMode::Rgb;
  else if (mode == "label") colorMode = ColorMode::Label;
  else if (mode == "cloud") colorMode = ColorMode::ByCloud;
  else if (mode != "height") {
    std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 2;
  }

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
  SyntheticTarget out;
  out.positions = static_cast<PackedPosition*>(a.cpuPtr);
  Allocation intensity{}, rgba{}, label{};
  if (colorMode == ColorMode::Intensity) {
    intensity = allocator.allocate(points * sizeof(IntensityValue), AllocationKind::Intensity);
    out.intensity = static_cast<IntensityValue*>(intensity.cpuPtr);
  } else if (colorMode == ColorMode::Rgb) {
    rgba = allocator.allocate(points * sizeof(Rgba8), AllocationKind::Rgba);
    out.rgba = static_cast<Rgba8*>(rgba.cpuPtr);
  } else if (colorMode == ColorMode::Label) {
    label = allocator.allocate(points * sizeof(LabelValue), AllocationKind::Label);
    out.label = static_cast<LabelValue*>(label.cpuPtr);
  }
  const auto t0 = std::chrono::steady_clock::now();
  const auto stats = generateSyntheticCloud(spec, out, nullptr);
  const double genMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!stats) return 1;

  CameraState cam;
  Viewport vp;
  vp.widthPx = width;
  vp.heightPx = height;
  camera::resetOrientation(cam, stats->principalYaw, stats->robustBounds);
  camera::fitBounds(cam, vp, stats->robustBounds, PivotSource::ActiveCenter);

  auto snapshotFor = [&] {
    RenderSceneSnapshot snap = test::makeSnapshot(cam, vp, pointSize);
    if (forceRound >= 0) snap.roundPoints = forceRound == 1;
    DrawCloud cloud = test::makeCloud(a.id, points, stats->origin, cam,
                                      static_cast<float>(stats->robustBounds.min.z - stats->origin.z),
                                      static_cast<float>(stats->robustBounds.max.z - stats->origin.z));
    cloud.colorMode = colorMode;
    cloud.intensity = intensity.id;
    cloud.rgba = rgba.id;
    cloud.label = label.id;
    if (stats->intensityLo) {
      cloud.intensityLow = static_cast<float>(*stats->intensityLo);
      cloud.intensityHigh = static_cast<float>(*stats->intensityHi);
    }
    cloud.solidColor = {64, 160, 255};
    snap.clouds = {cloud};
    return snap;
  };

  std::vector<double> gpuMs;
  bool round = false;
  for (int i = 0; i < frames + 5; ++i) {
    camera::rotate(cam, degToRad(1.0), 0.0);
    const RenderSceneSnapshot snap = snapshotFor();
    round = snap.roundPoints;
    const double ms = target.render(renderer, allocator, snap, nullptr);
    if (i >= 5) gpuMs.push_back(ms);  // skip warm-up frames
  }

  std::printf("device: %s\n", context->device()->name()->utf8String());
  std::printf("points: %llu  viewport: %ux%u px  point size: %.1f px (%s)  mode: %s  frames: %d\n",
              static_cast<unsigned long long>(points), width, height, static_cast<double>(pointSize),
              round ? "round" : "square", mode.c_str(), frames);
  std::printf("synthetic generation + stats: %.1f ms\n", genMs);
  // The mean is what sustained interaction feels like: 1000 / mean is the
  // frame rate of a continuous rotation (the angle changes every frame).
  double sum = 0.0;
  for (double ms : gpuMs) sum += ms;
  const double mean = sum / static_cast<double>(gpuMs.size());
  std::printf("GPU frame time: mean %.2f ms (%.1f fps)  p50 %.2f ms  p95 %.2f ms  max %.2f ms\n", mean,
              1000.0 / mean, percentile(gpuMs, 0.5), percentile(gpuMs, 0.95),
              *std::max_element(gpuMs.begin(), gpuMs.end()));

  if (pick) {
    // A 15 x 15 pick pass at the screen centre, alone in its command buffer.
    std::vector<double> pickMs;
    for (int i = 0; i < frames + 5; ++i) {
      RenderSceneSnapshot snap = snapshotFor();
      PickRequest request;
      request.pickRequestId = static_cast<uint64_t>(i) + 1;
      request.xPx = width / 2;
      request.yPx = height / 2;
      snap.picks = {request};
      NS::SharedPtr<NS::AutoreleasePool> pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
      MTL::CommandBuffer* cmd = context->queue()->commandBuffer();
      const uint64_t serial = allocator.beginFrame();
      const std::vector<PickTicket> tickets = renderer.encodePicks(snap, allocator, cmd);
      cmd->addCompletedHandler([&allocator, serial](MTL::CommandBuffer*) { allocator.frameCompleted(serial); });
      cmd->commit();
      cmd->waitUntilCompleted();
      if (i >= 5) pickMs.push_back((cmd->GPUEndTime() - cmd->GPUStartTime()) * 1000.0);
      const PickReadback r = MetalRenderer::readPick(tickets.at(0));
      if (r.failed) {
        std::fprintf(stderr, "pick failed\n");
        return 1;
      }
    }
    std::printf("GPU pick pass (15 x 15, every point): p50 %.2f ms  p95 %.2f ms  max %.2f ms\n",
                percentile(pickMs, 0.5), percentile(pickMs, 0.95), *std::max_element(pickMs.begin(), pickMs.end()));
  }
  for (const Allocation& alloc : {a, intensity, rgba, label}) {
    if (alloc.id != 0) allocator.release(alloc.id);
  }
  allocator.waitForAllFrames();
  return 0;
}
