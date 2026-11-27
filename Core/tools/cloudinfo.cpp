// cloudinfo: prints point cloud header information and per-stage timings
// using plain memory (no GPU).
//
// M0 status: PCD parsing arrives in M1. For now the tool can run the synthetic
// generator through the same coordinate chain the readers will use:
//   cloudinfo --synthetic [pointCount]

#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "data/SyntheticCloud.hpp"
#include "pointloom/data/Stats.hpp"

namespace {

void printVec(const char* label, pointloom::Vec3d v) {
  std::printf("  %-22s (%.4f, %.4f, %.4f)\n", label, v.x, v.y, v.z);
}

int runSynthetic(uint64_t count) {
  using namespace pointloom;
  SyntheticCloudSpec spec;
  spec.pointCount = count;
  std::vector<PackedPosition> positions(count);
  const auto t0 = std::chrono::steady_clock::now();
  const auto stats = generateSyntheticCloud(spec, positions.data(), nullptr);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!stats) {
    std::fprintf(stderr, "generation failed\n");
    return 1;
  }
  std::printf("synthetic cloud\n");
  std::printf("  %-22s %" PRIu64 "\n", "points", stats->pointCount);
  printVec("origin (world)", stats->origin);
  printVec("bounds min", stats->bounds.min);
  printVec("bounds max", stats->bounds.max);
  printVec("robust min", stats->robustBounds.min);
  printVec("robust max", stats->robustBounds.max);
  std::printf("  %-22s %.3f m\n", "max local magnitude", static_cast<double>(stats->maxLocalMagnitude));
  std::printf("  %-22s %.6f m\n", "float32 spacing @local", float32Spacing(stats->maxLocalMagnitude));
  if (stats->principalYaw) {
    std::printf("  %-22s %.2f deg\n", "principal XY direction", radToDeg(*stats->principalYaw));
  } else {
    std::printf("  %-22s none\n", "principal XY direction");
  }
  std::printf("  %-22s %.2f ms\n", "generate + stats", ms);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: cloudinfo <file-or-folder>...\n       cloudinfo --synthetic [pointCount]\n");
    return 2;
  }
  if (std::strcmp(argv[1], "--synthetic") == 0) {
    const uint64_t count = argc >= 3 ? std::strtoull(argv[2], nullptr, 10) : 100000;
    return runSynthetic(count == 0 ? 1 : count);
  }
  for (int i = 1; i < argc; ++i) {
    std::error_code ec;
    const std::filesystem::path path(argv[i]);
    const bool exists = std::filesystem::exists(path, ec);
    std::printf("%s: %s\n", argv[i],
                !exists ? "not found" : "PCD header parsing is not implemented yet (milestone M1)");
  }
  return 0;
}
