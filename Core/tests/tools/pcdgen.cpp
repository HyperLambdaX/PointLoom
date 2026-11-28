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
  // Attributes follow the scene: ASPRS classes (ground, vegetation, towers,
  // conductors, insulators), intensity and colour by class.
  uint64_t cachedIndex = ~uint64_t{0};
  SyntheticSample cached;
  const auto value = [&](uint64_t i, size_t f, uint32_t) -> double {
    if (i != cachedIndex) {
      cached = syntheticSample(scene, i);
      cachedIndex = i;
    }
    const std::string& name = spec.fields[f].name;
    if (name == "x") return cached.world.x;
    if (name == "y") return cached.world.y;
    if (name == "z") return cached.world.z;
    if (name == "intensity") return static_cast<double>(cached.intensity);
    if (name == "rgb") {
      const Rgba8 c = cached.color;
      return static_cast<double>(0xFF000000u | (uint32_t{c.r} << 16) | (uint32_t{c.g} << 8) | c.b);
    }
    if (name == "label") return static_cast<double>(cached.label);
    return 0.0;
  };
  test::writePcd(out, spec, value);
  std::printf("wrote %s (%llu points, %s)\n", out.c_str(), static_cast<unsigned long long>(points), format.c_str());
  return 0;
}
