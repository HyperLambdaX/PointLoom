// pcdgen: writes a large synthetic PCD for performance measurements (the
// corridor scene of SyntheticCloud at UTM scale). Test tool: it uses the
// test-only writer and liblzf, and is built only with the tests.
//
//   pcdgen <out.pcd> <points> <ascii|binary|binary_compressed> [xyz|xyzi|xyzrgb|xyzirgbl] [--f8]

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "data/SyntheticCloud.hpp"
#include "support/PcdTestWriter.hpp"

using namespace pointloom;

int main(int argc, char** argv) {
  if (argc < 4) {
    std::fprintf(stderr,
                 "usage: pcdgen <out.pcd> <points> <ascii|binary|binary_compressed> [xyz|xyzi|xyzrgb|xyzirgbl] [--f8]\n");
    return 2;
  }
  const std::string out = argv[1];
  const uint64_t points = std::strtoull(argv[2], nullptr, 10);
  const std::string format = argv[3];
  std::string fields = "xyzi";
  bool f8 = false;
  for (int i = 4; i < argc; ++i) {
    if (std::strcmp(argv[i], "--f8") == 0) f8 = true;
    else fields = argv[i];
  }

  test::PcdSpec spec;
  spec.width = points;
  if (format == "ascii") spec.format = io::PcdDataFormat::Ascii;
  else if (format == "binary") spec.format = io::PcdDataFormat::Binary;
  else if (format == "binary_compressed") spec.format = io::PcdDataFormat::BinaryCompressed;
  else {
    std::fprintf(stderr, "unknown format %s\n", format.c_str());
    return 2;
  }
  const uint32_t xyzSize = f8 ? 8 : 4;
  spec.fields = {{"x", 'F', xyzSize, 1}, {"y", 'F', xyzSize, 1}, {"z", 'F', xyzSize, 1}};
  if (fields == "xyzi" || fields == "xyzirgbl") spec.fields.push_back({"intensity", 'F', 4, 1});
  if (fields == "xyzrgb" || fields == "xyzirgbl") spec.fields.push_back({"rgb", 'F', 4, 1});
  if (fields == "xyzirgbl") spec.fields.push_back({"label", 'U', 4, 1});

  SyntheticCloudSpec scene;
  scene.pointCount = points;
  uint64_t cachedIndex = ~uint64_t{0};
  Vec3d cached;
  const auto value = [&](uint64_t i, size_t f, uint32_t) -> double {
    if (i != cachedIndex) {
      cached = syntheticPoint(scene, i);
      cachedIndex = i;
    }
    const std::string& name = spec.fields[f].name;
    if (name == "x") return cached.x;
    if (name == "y") return cached.y;
    if (name == "z") return cached.z;
    if (name == "intensity") return static_cast<double>((i * 2654435761u) % 4096) * 0.25;
    if (name == "rgb") {
      const auto shade = static_cast<uint32_t>(std::fmod(cached.z - scene.center.z + 10.0, 50.0) * 5.0) & 0xFF;
      return static_cast<double>(0xFF000000u | (shade << 16) | ((255 - shade) << 8) | 128u);
    }
    if (name == "label") return static_cast<double>(i % 7);
    return 0.0;
  };
  test::writePcd(out, spec, value);
  std::printf("wrote %s (%llu points, %s)\n", out.c_str(), static_cast<unsigned long long>(points), format.c_str());
  return 0;
}
