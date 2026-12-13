#include "data/Dataset.hpp"

#include <utility>

namespace pointloom {

namespace {

/// Index of `field` among x, y, z, or -1.
int coordinateAxis(const io::PcdHeader& layout, size_t field) noexcept {
  const int f = static_cast<int>(field);
  return f == layout.x ? 0 : f == layout.y ? 1 : f == layout.z ? 2 : -1;
}

double axisValue(const Vec3d& v, int axis) noexcept { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }

}  // namespace

Dataset::Dataset(std::filesystem::path path, io::CloudHeader header, double sourceQuantization)
    : path_(std::move(path)), header_(std::move(header)), sourceQuantization_(sourceQuantization) {}

io::ReadError Dataset::readFieldAsDouble(size_t fieldIndex, uint32_t component, double* out,
                                         const io::ReadControl& control) const {
  const io::PcdHeader& layout = header_.layout;
  if (fieldIndex >= layout.fields.size()) return io::ReadError::make(io::ReadErrorCode::Internal, "field");
  const io::PcdField& field = layout.fields[fieldIndex];
  if (field.isPadding() || component >= field.count) {
    return io::ReadError::make(io::ReadErrorCode::Internal, field.name);
  }
  if (header_.compressed()) return io::ReadError::make(io::ReadErrorCode::LazUnsupported);
  std::vector<bool> needed(layout.fields.size(), false);
  needed[fieldIndex] = true;
  io::RecordReader reader(layout, std::move(needed), control);
  if (io::ReadError e = reader.open(path_); !e.ok()) return e;

  const int index = static_cast<int>(fieldIndex);
  const uint64_t elementOffset = uint64_t{component} * field.size;
  const int axis = header_.scaled ? coordinateAxis(layout, fieldIndex) : -1;
  const double scale = axis >= 0 ? axisValue(header_.scale, axis) : 1.0;
  const double offset = axis >= 0 ? axisValue(header_.offset, axis) : 0.0;
  io::RecordBatch batch;
  while (reader.next(batch)) {
    for (size_t k = 0; k < batch.count; ++k) {
      const double v = io::loadAsDouble(batch.at(index, k) + elementOffset, field.type);
      out[batch.first + k] = axis >= 0 ? v * scale + offset : v;
    }
  }
  if (!reader.error().ok()) return reader.error();
  return reader.finish();
}

io::ReadError Dataset::readPositions(const std::vector<uint64_t>& records, std::vector<Vec3d>& out,
                                     const io::ReadControl& control) const {
  const io::PcdHeader& layout = header_.layout;
  out.assign(records.size(), Vec3d{});
  for (size_t i = 0; i < records.size(); ++i) {
    if (records[i] >= layout.pointCount || (i > 0 && records[i] <= records[i - 1])) {
      return io::ReadError::make(io::ReadErrorCode::Internal, "records");
    }
  }
  if (records.empty()) return {};
  if (header_.compressed()) return io::ReadError::make(io::ReadErrorCode::LazUnsupported);

  std::vector<bool> needed(layout.fields.size(), false);
  needed[static_cast<size_t>(layout.x)] = true;
  needed[static_cast<size_t>(layout.y)] = true;
  needed[static_cast<size_t>(layout.z)] = true;
  io::RecordReader reader(layout, std::move(needed), control);
  if (io::ReadError e = reader.open(path_); !e.ok()) return e;

  const io::ScalarType xt = layout.fields[static_cast<size_t>(layout.x)].type;
  const io::ScalarType yt = layout.fields[static_cast<size_t>(layout.y)].type;
  const io::ScalarType zt = layout.fields[static_cast<size_t>(layout.z)].type;
  const Vec3d scale = header_.scaled ? header_.scale : Vec3d{1.0, 1.0, 1.0};
  const Vec3d offset = header_.scaled ? header_.offset : Vec3d{};
  size_t next = 0;
  io::RecordBatch batch;
  while (next < records.size() && reader.next(batch)) {
    while (next < records.size() && records[next] < batch.first + batch.count) {
      const auto k = static_cast<size_t>(records[next] - batch.first);
      out[next] = Vec3d{io::loadAsDouble(batch.at(layout.x, k), xt) * scale.x + offset.x,
                        io::loadAsDouble(batch.at(layout.y, k), yt) * scale.y + offset.y,
                        io::loadAsDouble(batch.at(layout.z, k), zt) * scale.z + offset.z};
      ++next;
    }
  }
  if (!reader.error().ok()) return reader.error();
  return reader.finish();
}

}  // namespace pointloom
