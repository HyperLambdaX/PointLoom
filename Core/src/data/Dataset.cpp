#include "data/Dataset.hpp"

#include <utility>

namespace pointloom {

Dataset::Dataset(std::filesystem::path path, io::PcdHeader header, double sourceQuantization)
    : path_(std::move(path)), header_(std::move(header)), sourceQuantization_(sourceQuantization) {}

io::ReadError Dataset::readFieldAsDouble(size_t fieldIndex, uint32_t component, double* out,
                                         const io::ReadControl& control) const {
  if (fieldIndex >= header_.fields.size()) return io::ReadError::make(io::ReadErrorCode::Internal, "field");
  const io::PcdField& field = header_.fields[fieldIndex];
  if (field.isPadding() || component >= field.count) {
    return io::ReadError::make(io::ReadErrorCode::Internal, field.name);
  }
  std::vector<bool> needed(header_.fields.size(), false);
  needed[fieldIndex] = true;
  io::RecordReader reader(header_, std::move(needed), control);
  if (io::ReadError e = reader.open(path_); !e.ok()) return e;

  const int index = static_cast<int>(fieldIndex);
  const uint64_t elementOffset = uint64_t{component} * field.size;
  io::RecordBatch batch;
  while (reader.next(batch)) {
    for (size_t k = 0; k < batch.count; ++k) {
      out[batch.first + k] = io::loadAsDouble(batch.at(index, k) + elementOffset, field.type);
    }
  }
  if (!reader.error().ok()) return reader.error();
  return reader.finish();
}

io::ReadError Dataset::readPositions(const std::vector<uint64_t>& records, std::vector<Vec3d>& out,
                                     const io::ReadControl& control) const {
  out.assign(records.size(), Vec3d{});
  for (size_t i = 0; i < records.size(); ++i) {
    if (records[i] >= header_.pointCount || (i > 0 && records[i] <= records[i - 1])) {
      return io::ReadError::make(io::ReadErrorCode::Internal, "records");
    }
  }
  if (records.empty()) return {};

  std::vector<bool> needed(header_.fields.size(), false);
  needed[static_cast<size_t>(header_.x)] = true;
  needed[static_cast<size_t>(header_.y)] = true;
  needed[static_cast<size_t>(header_.z)] = true;
  io::RecordReader reader(header_, std::move(needed), control);
  if (io::ReadError e = reader.open(path_); !e.ok()) return e;

  const io::ScalarType xt = header_.fields[static_cast<size_t>(header_.x)].type;
  const io::ScalarType yt = header_.fields[static_cast<size_t>(header_.y)].type;
  const io::ScalarType zt = header_.fields[static_cast<size_t>(header_.z)].type;
  size_t next = 0;
  io::RecordBatch batch;
  while (next < records.size() && reader.next(batch)) {
    while (next < records.size() && records[next] < batch.first + batch.count) {
      const auto k = static_cast<size_t>(records[next] - batch.first);
      out[next] = Vec3d{io::loadAsDouble(batch.at(header_.x, k), xt), io::loadAsDouble(batch.at(header_.y, k), yt),
                        io::loadAsDouble(batch.at(header_.z, k), zt)};
      ++next;
    }
  }
  if (!reader.error().ok()) return reader.error();
  return reader.finish();
}

}  // namespace pointloom
