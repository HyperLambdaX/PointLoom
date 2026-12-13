// pcdgen: writes a large synthetic PCD or LAS for performance measurements
// and manual checks (the corridor scene of SyntheticCloud at UTM scale). Test
// tool: it uses the test-only writers and liblzf, and is built only with the
// tests.
//
//   pcdgen <out.pcd> <points> <ascii|binary|binary_compressed> [xyz|xyzi|xyzrgb|xyzirgbl] [--f8]
//   pcdgen <out.las> <points> las [--pf N] [--minor M] [--scale S] [--crs none|utm|utm-wkt|ftus|geo]
//          [--rgb8] [--extra N] [--laz]
//     --pf: point format 0-10 (default 3); --minor: LAS 1.M (default: the lowest that defines the format);
//     --scale: xyz scale (default 0.001); --crs: GeoTIFF UTM 50N in metres (default), the same as WKT,
//     a WKT compound CRS in US survey feet (coordinates in feet), WGS 84 degrees (GeoTIFF), or none;
//     --rgb8: 8-bit values in the 16-bit colour fields; --extra: extra bytes per record (with an
//     Extra Bytes VLR); --laz: set the compression bit (a header-only "LAZ" file, no real compression).

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "data/SyntheticCloud.hpp"
#include "support/LasTestWriter.hpp"
#include "support/PcdTestWriter.hpp"

using namespace pointloom;

namespace {

int writeLasFile(const std::string& out, uint64_t points, int argc, char** argv) {
  test::LasSpec spec;
  spec.pointFormat = 3;
  int minor = -1;
  std::string crs = "utm";
  bool rgb8 = false;
  spec.scale = {0.001, 0.001, 0.001};
  for (int i = 4; i < argc; ++i) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--pf" && more) spec.pointFormat = static_cast<uint8_t>(std::atoi(argv[++i]));
    else if (a == "--minor" && more) minor = std::atoi(argv[++i]);
    else if (a == "--scale" && more) {
      const double v = std::atof(argv[++i]);
      spec.scale = Vec3d{v, v, v};
    }
    else if (a == "--crs" && more) crs = argv[++i];
    else if (a == "--rgb8") rgb8 = true;
    else if (a == "--extra" && more) spec.extraBytes = static_cast<uint16_t>(std::atoi(argv[++i]));
    else if (a == "--laz") spec.formatFlags = 0x80;
    else {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      return 2;
    }
  }
  if (spec.pointFormat > 10) {
    std::fprintf(stderr, "point format 0-10\n");
    return 2;
  }
  spec.versionMinor = static_cast<uint8_t>(minor >= 0 ? minor : spec.pointFormat <= 3 ? 2 : spec.pointFormat <= 5 ? 3 : 4);
  spec.pointCount = points;
  if (spec.extraBytes > 0) spec.vlrs.push_back(test::extraBytesRecord({{"extra", 0, static_cast<uint8_t>(spec.extraBytes)}}));

  SyntheticCloudSpec scene;
  scene.pointCount = points;
  constexpr double kUsFoot = 1200.0 / 3937.0;
  // World coordinates in the file's units.
  auto world = [&](const Vec3d& w) -> Vec3d {
    if (crs == "ftus") return w / kUsFoot;
    if (crs == "geo") {
      const double lat = 31.0 + (w.y - scene.center.y) / 110574.0;
      const double lon = 117.0 + (w.x - scene.center.x) / (111320.0 * std::cos(31.0 * kPi / 180.0));
      return Vec3d{lon, lat, w.z};
    }
    return w;
  };
  const Vec3d center = world(scene.center);
  spec.offset = Vec3d{std::round(center.x), std::round(center.y), 0.0};
  if (crs == "geo") spec.scale = Vec3d{1e-7, 1e-7, spec.scale.z};
  if (crs == "utm") {
    const auto keys = test::geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}, {4099, 9001}},
                                           {{3073, "WGS 84 / UTM zone 50N"}});
    spec.vlrs.insert(spec.vlrs.end(), keys.begin(), keys.end());
  } else if (crs == "utm-wkt") {
    spec.vlrs.push_back(test::wktRecord(
        R"wkt(PROJCS["WGS 84 / UTM zone 50N",GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]],PRIMEM["Greenwich",0],UNIT["degree",0.0174532925199433]],PROJECTION["Transverse_Mercator"],PARAMETER["central_meridian",117],PARAMETER["scale_factor",0.9996],PARAMETER["false_easting",500000],UNIT["metre",1],AUTHORITY["EPSG","32650"]])wkt"));
    if (spec.versionMinor >= 4) spec.globalEncoding = 0x10;
  } else if (crs == "ftus") {
    spec.vlrs.push_back(test::wktRecord(
        R"wkt(COMPOUNDCRS["NAD83 / California zone 3 (ftUS) + NAVD88 height (ftUS)",PROJCRS["NAD83 / California zone 3 (ftUS)",BASEGEOGCRS["NAD83",ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["SPCS83 California zone 3 (US Survey feet)",METHOD["Lambert Conic Conformal (2SP)"]],CS[Cartesian,2],AXIS["easting (X)",east,LENGTHUNIT["US survey foot",0.304800609601219]],AXIS["northing (Y)",north,LENGTHUNIT["US survey foot",0.304800609601219]],ID["EPSG",2227]],VERTCRS["NAVD88 height (ftUS)",VDATUM["North American Vertical Datum 1988"],CS[vertical,1],AXIS["gravity-related height (H)",up,LENGTHUNIT["US survey foot",0.304800609601219]],ID["EPSG",6360]]])wkt"));
    if (spec.versionMinor >= 4) spec.globalEncoding = 0x10;
  } else if (crs == "geo") {
    const auto keys = test::geoTiffRecords({{1024, 2}, {2048, 4326}}, {{2049, "WGS 84"}});
    spec.vlrs.insert(spec.vlrs.end(), keys.begin(), keys.end());
  } else if (crs != "none") {
    std::fprintf(stderr, "unknown --crs %s\n", crs.c_str());
    return 2;
  }

  const test::LasPointFn point = [&](uint64_t i) {
    const SyntheticSample sample = syntheticSample(scene, i);
    const Vec3d w = world(sample.world);
    test::LasPoint p;
    p.x = static_cast<int32_t>(std::llround((w.x - spec.offset.x) / spec.scale.x));
    p.y = static_cast<int32_t>(std::llround((w.y - spec.offset.y) / spec.scale.y));
    p.z = static_cast<int32_t>(std::llround((w.z - spec.offset.z) / spec.scale.z));
    p.intensity = static_cast<uint16_t>(sample.intensity * 257.0f);
    p.classification = static_cast<uint8_t>(sample.label);
    p.gpsTime = 1.0e-3 * static_cast<double>(i);
    const uint16_t k = rgb8 ? 1 : 257;
    p.red = static_cast<uint16_t>(sample.color.r * k);
    p.green = static_cast<uint16_t>(sample.color.g * k);
    p.blue = static_cast<uint16_t>(sample.color.b * k);
    return p;
  };
  test::writeLas(out, spec, point);
  std::printf("wrote %s (%llu points, LAS 1.%u, point format %u, crs %s%s)\n", out.c_str(),
              static_cast<unsigned long long>(points), spec.versionMinor, spec.pointFormat, crs.c_str(),
              spec.formatFlags != 0 ? ", compression bit" : "");
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) {
    std::fprintf(stderr,
                 "usage: pcdgen <out.pcd> <points> <ascii|binary|binary_compressed> [xyz|xyzi|xyzrgb|xyzirgbl] [--f8]\n"
                 "       pcdgen <out.las> <points> las [--pf N] [--minor M] [--scale S] [--crs none|utm|utm-wkt|ftus|geo]\n"
                 "              [--rgb8] [--extra N] [--laz]\n");
    return 2;
  }
  const std::string out = argv[1];
  const uint64_t points = std::strtoull(argv[2], nullptr, 10);
  const std::string format = argv[3];
  if (format == "las") return writeLasFile(out, points, argc, argv);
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
