// render_bench: offscreen GPU timing for the point pipeline and the pick pass.
//   render_bench [pointCount=10000000] [width=2880] [height=1800] [frames=120] [pointSizePx=4]
//                [--mode height|intensity|rgb|label|cloud] [--square | --round] [--pick]
//                [--load <file.pcd>] [--cloud <file.pcd|las>] [--edl] [--light] [--save <image.bmp>]
// Prints GPU time per frame (mean, p50 / p95). Points larger than 3 px are
// round unless --square or --round says otherwise. --pick also times a
// 15 x 15 and a 61 x 61 pick pass over every point. --load decodes the file
// over and over on two background threads meanwhile (SPEC 11 M4: picking
// under load). --cloud draws that file instead of the synthetic cloud
// (pointCount is then ignored), --edl turns on Eye-Dome Lighting, --light
// uses the light canvas, and --save writes the first frame (the fitted view)
// as a 24-bit BMP. Used for the performance measurements.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <optional>
#include <thread>
#include <vector>

#include "../tests/MetalTestSupport.hpp"
#include "data/SyntheticCloud.hpp"
#include "io/CloudDecoder.hpp"
#include "io/CloudHeader.hpp"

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
  std::string loadPath, cloudPath, savePath;
  bool edl = false, light = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--mode" && i + 1 < argc) {
      mode = argv[++i];
    } else if (arg == "--load" && i + 1 < argc) {
      loadPath = argv[++i];
    } else if (arg == "--cloud" && i + 1 < argc) {
      cloudPath = argv[++i];
    } else if (arg == "--save" && i + 1 < argc) {
      savePath = argv[++i];
    } else if (arg == "--edl") {
      edl = true;
    } else if (arg == "--light") {
      light = true;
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
  uint64_t points = std::strtoull(arg(0, "10000000").c_str(), nullptr, 10);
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

  Allocation a{}, intensity{}, rgba{}, label{};
  std::optional<CloudStats> stats;
  const auto t0 = std::chrono::steady_clock::now();
  if (cloudPath.empty()) {
    SyntheticCloudSpec spec;
    spec.pointCount = points;
    a = allocator.allocate(points * sizeof(PackedPosition), AllocationKind::Positions);
    SyntheticTarget out;
    out.positions = static_cast<PackedPosition*>(a.cpuPtr);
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
    stats = generateSyntheticCloud(spec, out, nullptr);
  } else {
    // A real file, decoded like the engine does (all points, block shuffle).
    io::CloudHeader header;
    if (!io::readCloudHeader(cloudPath, header).ok()) {
      std::fprintf(stderr, "cannot read %s\n", cloudPath.c_str());
      return 1;
    }
    const io::DecodePlan plan = io::planDecode(header);
    a = allocator.allocate(plan.capacity * sizeof(PackedPosition), AllocationKind::Positions);
    io::DecodeTarget into;
    into.capacity = plan.capacity;
    into.positions = static_cast<PackedPosition*>(a.cpuPtr);
    if (plan.intensity) {
      intensity = allocator.allocate(plan.capacity * sizeof(IntensityValue), AllocationKind::Intensity);
      into.intensity = static_cast<IntensityValue*>(intensity.cpuPtr);
    }
    if (plan.rgba) {
      rgba = allocator.allocate(plan.capacity * sizeof(Rgba8), AllocationKind::Rgba);
      into.rgba = static_cast<Rgba8*>(rgba.cpuPtr);
    }
    if (plan.label) {
      label = allocator.allocate(plan.capacity * sizeof(LabelValue), AllocationKind::Label);
      into.label = static_cast<LabelValue*>(label.cpuPtr);
    }
    io::DecodeResult r = io::decodeCloud(cloudPath, header, into, io::DecodeOptions{}, nullptr);
    if (!r.ok()) {
      std::fprintf(stderr, "cannot decode %s\n", cloudPath.c_str());
      return 1;
    }
    points = r.stats.loadedPointCount;
    stats = r.stats;
  }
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
    snap.edl.enabled = edl;
    snap.edl.radiusPx = kEdlRadiusPt * 2.0f;  // a 2x display
    snap.theme = light ? CanvasTheme::Light : CanvasTheme::Dark;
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

  // Background load: two threads decode the file into plain memory, again and
  // again, like the engine's two decode threads during prefetching.
  std::atomic<bool> stopLoad{false};
  std::atomic<uint64_t> decodes{0};
  std::vector<std::thread> loaders;
  if (!loadPath.empty()) {
    io::CloudHeader header;
    if (!io::readCloudHeader(loadPath, header).ok()) {
      std::fprintf(stderr, "cannot read %s\n", loadPath.c_str());
      return 1;
    }
    for (int t = 0; t < 2; ++t) {
      loaders.emplace_back([&, header] {
        const io::DecodePlan plan = io::planDecode(header);
        std::vector<PackedPosition> pos(plan.capacity);
        std::vector<IntensityValue> inten(plan.intensity ? plan.capacity : 0);
        std::vector<Rgba8> rgb(plan.rgba ? plan.capacity : 0);
        std::vector<LabelValue> lab(plan.label ? plan.capacity : 0);
        io::DecodeTarget target;
        target.capacity = plan.capacity;
        target.positions = pos.data();
        target.intensity = plan.intensity ? inten.data() : nullptr;
        target.rgba = plan.rgba ? rgb.data() : nullptr;
        target.label = plan.label ? lab.data() : nullptr;
        while (!stopLoad.load()) {
          const io::DecodeResult r = io::decodeCloud(loadPath, header, target, io::DecodeOptions{}, &stopLoad);
          if (r.ok()) decodes.fetch_add(1);
        }
      });
    }
  }
  auto stopLoaders = [&] {
    stopLoad.store(true);
    for (std::thread& t : loaders) t.join();
    loaders.clear();
  };

  if (!savePath.empty()) {
    // The fitted view, before the benchmark rotates it.
    test::Image image;
    target.render(renderer, allocator, snapshotFor(), &image);
    std::FILE* f = std::fopen(savePath.c_str(), "wb");
    if (f == nullptr) {
      std::fprintf(stderr, "cannot write %s\n", savePath.c_str());
      return 1;
    }
    const uint32_t row = (width * 3 + 3) & ~3u, size = 54 + row * height;
    uint8_t header[54] = {'B', 'M'};
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(header + at, &v, 4); };
    put32(2, size);
    put32(10, 54);
    put32(14, 40);
    put32(18, width);
    put32(22, static_cast<uint32_t>(-static_cast<int32_t>(height)));  // top-down rows
    header[26] = 1;
    header[28] = 24;
    std::fwrite(header, 1, sizeof(header), f);
    std::vector<uint8_t> line(row, 0);
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        const auto px = image.at(x, y);  // B, G, R, A
        line[x * 3] = px[0];
        line[x * 3 + 1] = px[1];
        line[x * 3 + 2] = px[2];
      }
      std::fwrite(line.data(), 1, row, f);
    }
    std::fclose(f);
  }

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
  std::printf("points: %llu  viewport: %ux%u px  point size: %.1f px (%s)  mode: %s  frames: %d%s%s\n",
              static_cast<unsigned long long>(points), width, height, static_cast<double>(pointSize),
              round ? "round" : "square", mode.c_str(), frames, edl ? "  EDL" : "", light ? "  light" : "");
  std::printf("%s: %.1f ms\n", cloudPath.empty() ? "synthetic generation + stats" : "decoding", genMs);
  if (!loadPath.empty()) std::printf("background: decoding %s on 2 threads\n", loadPath.c_str());
  // The mean is what sustained interaction feels like: 1000 / mean is the
  // frame rate of a continuous rotation (the angle changes every frame).
  double sum = 0.0;
  for (double ms : gpuMs) sum += ms;
  const double mean = sum / static_cast<double>(gpuMs.size());
  std::printf("GPU frame time: mean %.2f ms (%.1f fps)  p50 %.2f ms  p95 %.2f ms  max %.2f ms\n", mean,
              1000.0 / mean, percentile(gpuMs, 0.5), percentile(gpuMs, 0.95),
              *std::max_element(gpuMs.begin(), gpuMs.end()));

  for (const uint32_t windowPx : {15u, 61u}) {
    if (!pick) break;
    // A pick pass at the screen centre, alone in its command buffer.
    std::vector<double> pickMs;
    for (int i = 0; i < frames + 5; ++i) {
      RenderSceneSnapshot snap = snapshotFor();
      PickRequest request;
      request.pickRequestId = static_cast<uint64_t>(i) + 1;
      request.xPx = width / 2;
      request.yPx = height / 2;
      request.windowPx = windowPx;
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
        stopLoaders();
        return 1;
      }
    }
    std::printf("GPU pick pass (%u x %u, every point): p50 %.2f ms  p95 %.2f ms  max %.2f ms\n", windowPx, windowPx,
                percentile(pickMs, 0.5), percentile(pickMs, 0.95), *std::max_element(pickMs.begin(), pickMs.end()));
  }
  stopLoaders();
  if (!loadPath.empty()) {
    std::printf("background decodes completed meanwhile: %llu\n", static_cast<unsigned long long>(decodes.load()));
  }
  for (const Allocation& alloc : {a, intensity, rgba, label}) {
    if (alloc.id != 0) allocator.release(alloc.id);
  }
  allocator.waitForAllFrames();
  return 0;
}
