// Writes the PCL fixtures with pcl::PCDWriter only (ascii, binary,
// binary_compressed). Each cloud is a pcl::PCLPointCloud2 with an explicit
// field layout, so gaps between fields become "_" padding fields exactly as
// PCL produces them for padded point types.
//
// Values follow the formulas in Core/tests/fixtures/README.md (and
// Core/tests/support/ReferenceCloud.hpp); keep the three in sync.
//
// Usage: gen_pcl_fixtures <output-dir>

#include <pcl/PCLPointCloud2.h>
#include <pcl/io/pcd_io.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

// ---- Reference formulas (record index i) ----------------------------------
double refX(std::uint64_t i) { return 0.25 * static_cast<double>(i % 64); }
double refY(std::uint64_t i) { return 0.5 * static_cast<double>((i / 64) % 64); }
double refZ(std::uint64_t i) { return 0.125 * static_cast<double>(i % 16) - 1.0; }
std::uint32_t refIntensity(std::uint64_t i) { return static_cast<std::uint32_t>((i * 7) % 251); }
std::uint32_t refRed(std::uint64_t i) { return static_cast<std::uint32_t>((i * 37 + 11) % 256); }
std::uint32_t refGreen(std::uint64_t i) { return static_cast<std::uint32_t>((i * 91 + 7) % 256); }
std::uint32_t refBlue(std::uint64_t i) { return static_cast<std::uint32_t>((i * 13 + 3) % 256); }
std::uint32_t refAlpha(std::uint64_t i) { return static_cast<std::uint32_t>((i * 5) % 256); }
std::uint32_t refRgbBits(std::uint64_t i) { return 0xFF000000u | (refRed(i) << 16) | (refGreen(i) << 8) | refBlue(i); }
std::uint32_t refRgbaBits(std::uint64_t i) {
  return (refAlpha(i) << 24) | (refRed(i) << 16) | (refGreen(i) << 8) | refBlue(i);
}
std::uint32_t refLabel(std::uint64_t i) { return static_cast<std::uint32_t>(i % 7); }
// Records 3, 13, 23, ... x = NaN; 6, 16, ... y = +Inf; 8, 18, ... z = -Inf.
bool invalidAt(std::uint64_t i, int axis) {
  const std::uint64_t r = i % 10;
  return (axis == 0 && r == 3) || (axis == 1 && r == 6) || (axis == 2 && r == 8);
}

struct Field {
  std::string name;
  std::uint8_t datatype;
  std::uint32_t offset;
  std::uint32_t count;
};

struct CloudSpec {
  std::string name;
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t pointStep;
  std::vector<Field> fields;
  bool invalidPoints = false;
  double base[3] = {0.0, 0.0, 0.0};
  Eigen::Vector4f origin = Eigen::Vector4f::Zero();
  Eigen::Quaternionf orientation = Eigen::Quaternionf::Identity();
};

template <typename T>
void put(std::vector<std::uint8_t>& data, std::size_t at, T v) {
  std::memcpy(data.data() + at, &v, sizeof(T));
}

double value(const CloudSpec& spec, const std::string& name, std::uint64_t i, std::uint32_t e) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  if (name == "x") return spec.invalidPoints && invalidAt(i, 0) ? nan : spec.base[0] + refX(i);
  if (name == "y") return spec.invalidPoints && invalidAt(i, 1) ? inf : spec.base[1] + refY(i);
  if (name == "z") return spec.invalidPoints && invalidAt(i, 2) ? -inf : spec.base[2] + refZ(i);
  if (name == "intensity") return refIntensity(i);
  if (name == "r") return refRed(i);
  if (name == "g") return refGreen(i);
  if (name == "b") return refBlue(i);
  if (name == "label") return refLabel(i);
  if (name == "cluster_id") return static_cast<double>(i % 5);
  if (name == "ring") return static_cast<double>(i % 32);
  if (name == "timestamp") return 1700000000.0 + 0.5 * static_cast<double>(i);
  if (name == "normal") return e == 0 ? 0.5 : (e == 1 ? -0.25 : 0.125 * static_cast<double>(i % 8));
  if (name == "curvature") return 0.0625 * static_cast<double>(i % 4);
  return 0.0;
}

pcl::PCLPointCloud2 build(const CloudSpec& spec) {
  pcl::PCLPointCloud2 cloud;
  cloud.width = spec.width;
  cloud.height = spec.height;
  cloud.point_step = spec.pointStep;
  cloud.row_step = spec.pointStep * spec.width;
  cloud.is_dense = !spec.invalidPoints;
  for (const Field& f : spec.fields) {
    pcl::PCLPointField pf;
    pf.name = f.name;
    pf.offset = f.offset;
    pf.datatype = f.datatype;
    pf.count = f.count;
    cloud.fields.push_back(pf);
  }
  const std::uint64_t n = std::uint64_t{spec.width} * spec.height;
  cloud.data.assign(n * spec.pointStep, 0);  // gaps stay zero
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t rec = i * spec.pointStep;
    for (const Field& f : spec.fields) {
      for (std::uint32_t e = 0; e < f.count; ++e) {
        const double v = value(spec, f.name, i, e);
        switch (f.datatype) {
          case pcl::PCLPointField::FLOAT32:
            if (f.name == "rgb") put(cloud.data, rec + f.offset, refRgbBits(i));  // PCL packs rgb into a float
            else put(cloud.data, rec + f.offset + 4 * e, static_cast<float>(v));
            break;
          case pcl::PCLPointField::FLOAT64: put(cloud.data, rec + f.offset + 8 * e, v); break;
          case pcl::PCLPointField::UINT8: put(cloud.data, rec + f.offset + e, static_cast<std::uint8_t>(v)); break;
          case pcl::PCLPointField::UINT16: put(cloud.data, rec + f.offset + 2 * e, static_cast<std::uint16_t>(v)); break;
          case pcl::PCLPointField::UINT32:
            if (f.name == "rgba") put(cloud.data, rec + f.offset, refRgbaBits(i));
            else put(cloud.data, rec + f.offset + 4 * e, static_cast<std::uint32_t>(v));
            break;
          default: std::fprintf(stderr, "unsupported datatype in %s\n", spec.name.c_str()); std::exit(1);
        }
      }
    }
  }
  return cloud;
}

std::vector<CloudSpec> clouds() {
  using F = pcl::PCLPointField;
  std::vector<CloudSpec> out;
  // x y z only.
  out.push_back({"xyz", 40, 1, 12, {{"x", F::FLOAT32, 0, 1}, {"y", F::FLOAT32, 4, 1}, {"z", F::FLOAT32, 8, 1}}});
  // PointXYZI's memory layout: 4 bytes of padding after z, 12 after intensity.
  out.push_back({"xyzi_padded", 40, 1, 32,
                 {{"x", F::FLOAT32, 0, 1}, {"y", F::FLOAT32, 4, 1}, {"z", F::FLOAT32, 8, 1}, {"intensity", F::FLOAT32, 16, 1}},
                 true});
  // PointXYZRGB's layout: rgb packed into a float (alpha 255 -> many NaN bit patterns).
  out.push_back({"xyzrgb_padded", 40, 1, 32,
                 {{"x", F::FLOAT32, 0, 1}, {"y", F::FLOAT32, 4, 1}, {"z", F::FLOAT32, 8, 1}, {"rgb", F::FLOAT32, 16, 1}}});
  // rgba (U4) and label (U4).
  out.push_back({"xyz_rgba_label", 40, 1, 20,
                 {{"x", F::FLOAT32, 0, 1},
                  {"y", F::FLOAT32, 4, 1},
                  {"z", F::FLOAT32, 8, 1},
                  {"rgba", F::UINT32, 12, 1},
                  {"label", F::UINT32, 16, 1}}});
  // A COUNT 3 field, plus a U2 intensity.
  out.push_back({"normal_count3", 40, 1, 32,
                 {{"x", F::FLOAT32, 0, 1},
                  {"y", F::FLOAT32, 4, 1},
                  {"z", F::FLOAT32, 8, 1},
                  {"normal", F::FLOAT32, 12, 3},
                  {"curvature", F::FLOAT32, 24, 1},
                  {"intensity", F::UINT16, 28, 1}}});
  // Organized 8 x 5, float64 coordinates at UTM scale, invalid points, U1
  // intensity and a non-trivial VIEWPOINT (stored, never applied).
  CloudSpec utm{"xyz_f8_utm_organized", 8, 5, 32,
                {{"x", F::FLOAT64, 0, 1}, {"y", F::FLOAT64, 8, 1}, {"z", F::FLOAT64, 16, 1}, {"intensity", F::UINT8, 24, 1}},
                true};
  utm.base[0] = 500000.0;
  utm.base[1] = 3500000.0;
  utm.base[2] = 50.0;
  utm.origin = Eigen::Vector4f(10.0f, 20.0f, 30.0f, 0.0f);
  utm.orientation = Eigen::Quaternionf(0.0f, 0.0f, 0.0f, 1.0f);
  out.push_back(utm);
  // Fields the viewer does not display, mixed sizes.
  out.push_back({"extra_fields", 40, 1, 28,
                 {{"x", F::FLOAT32, 0, 1},
                  {"y", F::FLOAT32, 4, 1},
                  {"z", F::FLOAT32, 8, 1},
                  {"cluster_id", F::UINT32, 12, 1},
                  {"ring", F::UINT16, 16, 1},
                  {"label", F::UINT16, 18, 1},
                  {"timestamp", F::FLOAT64, 20, 1}}});
  // Separate r g b bytes.
  out.push_back({"xyz_r_g_b", 40, 1, 16,
                 {{"x", F::FLOAT32, 0, 1},
                  {"y", F::FLOAT32, 4, 1},
                  {"z", F::FLOAT32, 8, 1},
                  {"r", F::UINT8, 12, 1},
                  {"g", F::UINT8, 13, 1},
                  {"b", F::UINT8, 14, 1}}});
  // No points at all.
  out.push_back({"empty", 0, 1, 12, {{"x", F::FLOAT32, 0, 1}, {"y", F::FLOAT32, 4, 1}, {"z", F::FLOAT32, 8, 1}}});
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: gen_pcl_fixtures <output-dir>\n");
    return 2;
  }
  const std::string dir = argv[1];
  pcl::PCDWriter writer;
  for (const CloudSpec& spec : clouds()) {
    const pcl::PCLPointCloud2 cloud = build(spec);
    const std::string stem = dir + "/" + spec.name;
    // precision 12: enough digits for every reference value (timestamps need 11).
    if (writer.writeASCII(stem + "_ascii.pcd", cloud, spec.origin, spec.orientation, 12) != 0 ||
        writer.writeBinary(stem + "_binary.pcd", cloud, spec.origin, spec.orientation) != 0 ||
        writer.writeBinaryCompressed(stem + "_binary_compressed.pcd", cloud, spec.origin, spec.orientation) != 0) {
      std::fprintf(stderr, "failed to write %s\n", spec.name.c_str());
      return 1;
    }
    std::printf("wrote %s_{ascii,binary,binary_compressed}.pcd\n", stem.c_str());
  }
  return 0;
}
