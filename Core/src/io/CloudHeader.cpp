#include "io/CloudHeader.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "io/LasHeader.hpp"
#include "pointloom/data/Stats.hpp"

namespace pointloom::io {
namespace {

bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
  if (s.size() <= suffix.size()) return false;
  for (size_t i = 0; i < suffix.size(); ++i) {
    char c = s[s.size() - suffix.size() + i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != suffix[i]) return false;
  }
  return true;
}

}  // namespace

std::vector<FieldDescription> CloudHeader::fieldDescriptions() const {
  if (las != nullptr) return las->fields;
  std::vector<FieldDescription> out;
  out.reserve(layout.fields.size());
  for (const PcdField& f : layout.fields) out.push_back(FieldDescription{f.name, f.typeChar, f.size, f.count, 0});
  return out;
}

CloudHeader CloudHeader::fromPcd(PcdHeader header) {
  CloudHeader h;
  h.format = CloudFormat::Pcd;
  h.layout = std::move(header);
  return h;
}

bool hasLasExtension(std::string_view fileName) noexcept {
  return endsWithIgnoreCase(fileName, ".las") || endsWithIgnoreCase(fileName, ".laz");
}

bool hasCloudExtension(std::string_view fileName) noexcept {
  return endsWithIgnoreCase(fileName, ".pcd") || hasLasExtension(fileName);
}

ReadError readCloudHeader(const std::filesystem::path& path, CloudHeader& out) {
  if (hasLasExtension(path.filename().string())) return readLasHeader(path, out);
  PcdHeader pcd;
  const ReadError e = readPcdHeader(path, pcd);
  out = CloudHeader::fromPcd(std::move(pcd));
  return e;
}

double sourceQuantizationMetres(const CloudHeader& header, const Bounds3d& sourceBounds) noexcept {
  if (sourceBounds.empty()) return 0.0;
  const double horizontal = header.crs.horizontal.metresPerUnit;
  const double vertical = header.crs.vertical.metresPerUnit;
  if (header.las != nullptr) {
    return std::max({std::fabs(header.scale.x) * horizontal, std::fabs(header.scale.y) * horizontal,
                     std::fabs(header.scale.z) * vertical});
  }
  const PcdHeader& h = header.layout;
  if (h.x < 0 || h.y < 0 || h.z < 0) return 0.0;
  const double lo[3] = {sourceBounds.min.x, sourceBounds.min.y, sourceBounds.min.z};
  const double hi[3] = {sourceBounds.max.x, sourceBounds.max.y, sourceBounds.max.z};
  const int fields[3] = {h.x, h.y, h.z};
  const double units[3] = {horizontal, horizontal, vertical};
  double q = 0.0;
  for (int a = 0; a < 3; ++a) {
    const double magnitude = std::max(std::fabs(lo[a]), std::fabs(hi[a]));
    const ScalarType t = h.fields[static_cast<size_t>(fields[a])].type;
    double spacing = 1.0;  // integer coordinates: one unit
    if (t == ScalarType::Float32) spacing = float32Spacing(magnitude);
    else if (t == ScalarType::Float64) spacing = float64Spacing(magnitude);
    q = std::max(q, spacing * units[a]);
  }
  return q;
}

}  // namespace pointloom::io
