#include "data/Dataset.hpp"

#include <limits>
#include <utility>

#include "io/FileAccess.hpp"
#include "io/Scalar.hpp"

namespace pointloom {

namespace {

/// Index of `field` among x, y, z, or -1.
int coordinateAxis(const io::PcdHeader& layout, size_t field) noexcept {
  const int f = static_cast<int>(field);
  return f == layout.x ? 0 : f == layout.y ? 1 : f == layout.z ? 2 : -1;
}

double axisValue(const Vec3d& v, int axis) noexcept { return axis == 0 ? v.x : axis == 1 ? v.y : v.z; }

int64_t loadAsInt64(const uint8_t* p, io::ScalarType t) noexcept {
  switch (t) {
    case io::ScalarType::Int8: return io::loadUnaligned<int8_t>(p);
    case io::ScalarType::Int16: return io::loadUnaligned<int16_t>(p);
    case io::ScalarType::Int32: return io::loadUnaligned<int32_t>(p);
    case io::ScalarType::Int64: return io::loadUnaligned<int64_t>(p);
    default: return 0;
  }
}

uint64_t loadAsUInt64(const uint8_t* p, io::ScalarType t) noexcept {
  switch (t) {
    case io::ScalarType::UInt8: return io::loadUnaligned<uint8_t>(p);
    case io::ScalarType::UInt16: return io::loadUnaligned<uint16_t>(p);
    case io::ScalarType::UInt32: return io::loadUnaligned<uint32_t>(p);
    case io::ScalarType::UInt64: return io::loadUnaligned<uint64_t>(p);
    default: return 0;
  }
}

template <typename FieldPtrFn>
void extractPointRecord(const io::CloudHeader& header, uint64_t recordIndex, FieldPtrFn&& fieldPtr,
                        const uint8_t* rawRecord, size_t rawRecordBytes, SourcePointRecord& out, int lasRgbShift) {
  const io::PcdHeader& layout = header.layout;
  out = SourcePointRecord{};
  out.recordIndex = recordIndex;

  const Vec3d scale = header.scaled ? header.scale : Vec3d{1.0, 1.0, 1.0};
  const Vec3d offset = header.scaled ? header.offset : Vec3d{};
  const io::ScalarType xt = layout.fields[static_cast<size_t>(layout.x)].type;
  const io::ScalarType yt = layout.fields[static_cast<size_t>(layout.y)].type;
  const io::ScalarType zt = layout.fields[static_cast<size_t>(layout.z)].type;
  out.position = Vec3d{
      io::loadAsDouble(fieldPtr(layout.x), xt) * scale.x + offset.x,
      io::loadAsDouble(fieldPtr(layout.y), yt) * scale.y + offset.y,
      io::loadAsDouble(fieldPtr(layout.z), zt) * scale.z + offset.z,
  };

  if (layout.hasIntensity()) {
    const auto& f = layout.fields[static_cast<size_t>(layout.intensity)];
    out.hasIntensity = true;
    out.intensity = io::loadAsDouble(fieldPtr(layout.intensity), f.type);
  }

  switch (layout.colorSource) {
    case io::ColorSource::Rgba:
    case io::ColorSource::Rgb: {
      const Rgba8 c = io::unpackArgb(io::loadUnaligned<uint32_t>(fieldPtr(layout.color)),
                                     layout.colorSource == io::ColorSource::Rgba);
      out.hasColor = true;
      out.r = c.r;
      out.g = c.g;
      out.b = c.b;
      break;
    }
    case io::ColorSource::SeparateRgb: {
      const auto& rf = layout.fields[static_cast<size_t>(layout.red)];
      const auto& gf = layout.fields[static_cast<size_t>(layout.green)];
      const auto& bf = layout.fields[static_cast<size_t>(layout.blue)];
      auto toByte = [](const uint8_t* p, const io::PcdField& f) -> uint8_t {
        if (f.type == io::ScalarType::UInt8) return io::loadUnaligned<uint8_t>(p);
        const double v = io::loadAsDouble(p, f.type);
        const double scaled = (io::isFloatType(f.type) && v >= 0.0 && v <= 1.0) ? v * 255.0 : v;
        if (!std::isfinite(scaled) || scaled <= 0.0) return 0;
        if (scaled >= 255.0) return 255;
        return static_cast<uint8_t>(scaled + 0.5);
      };
      out.hasColor = true;
      out.r = toByte(fieldPtr(layout.red), rf);
      out.g = toByte(fieldPtr(layout.green), gf);
      out.b = toByte(fieldPtr(layout.blue), bf);
      break;
    }
    case io::ColorSource::Rgb16: {
      const uint16_t r16 = io::loadUnaligned<uint16_t>(fieldPtr(layout.red));
      const uint16_t g16 = io::loadUnaligned<uint16_t>(fieldPtr(layout.green));
      const uint16_t b16 = io::loadUnaligned<uint16_t>(fieldPtr(layout.blue));
      const int shift = lasRgbShift >= 0 ? lasRgbShift : (((r16 | g16 | b16) > 255u) ? 8 : 0);
      out.hasColor = true;
      out.r = static_cast<uint8_t>(r16 >> shift);
      out.g = static_cast<uint8_t>(g16 >> shift);
      out.b = static_cast<uint8_t>(b16 >> shift);
      break;
    }
    case io::ColorSource::None:
      break;
  }

  if (layout.hasLabel()) {
    const auto& f = layout.fields[static_cast<size_t>(layout.label)];
    out.hasLabel = true;
    out.label = io::loadAsLabel(fieldPtr(layout.label), f.type) & header.labelMask;
  }

  if (header.las != nullptr && rawRecord != nullptr && header.las->recordLength > header.las->standardRecordLength) {
    uint64_t extraOff = header.las->standardRecordLength;
    for (size_t fi = header.las->extraBytesFirstField; fi < header.las->fields.size(); ++fi) {
      const io::FieldDescription& f = header.las->fields[fi];
      const uint64_t fieldBytes = uint64_t{f.size} * uint64_t{f.count};
      if (f.size == 0 || f.count == 0 || extraOff > rawRecordBytes || fieldBytes > rawRecordBytes - extraOff) break;
      SourcePointField spf;
      spf.name = f.name;
      spf.typeChar = f.scaled ? 'F' : f.typeChar;
      spf.count = f.count;
      const uint32_t n = std::min<uint32_t>(f.count, 16u);
      for (uint32_t c = 0; c < n; ++c) {
        const uint8_t* ptr = rawRecord + extraOff + uint64_t{c} * f.size;
        const double sc = (f.scaled && c < 3) ? f.scale[c] : 1.0;
        const double off = (f.scaled && c < 3) ? f.offset[c] : 0.0;
        if (f.typeChar == 'F') {
          double v = 0.0;
          if (f.size == 4) { float fv = 0; std::memcpy(&fv, ptr, 4); v = fv; }
          else if (f.size == 8) { std::memcpy(&v, ptr, 8); }
          spf.floats.push_back(f.scaled ? v * sc + off : v);
        } else if (f.typeChar == 'I') {
          int64_t v = 0;
          if (f.size == 1) { int8_t iv = 0; std::memcpy(&iv, ptr, 1); v = iv; }
          else if (f.size == 2) { int16_t iv = 0; std::memcpy(&iv, ptr, 2); v = iv; }
          else if (f.size == 4) { int32_t iv = 0; std::memcpy(&iv, ptr, 4); v = iv; }
          else if (f.size == 8) { std::memcpy(&v, ptr, 8); }
          if (f.scaled) spf.floats.push_back(static_cast<double>(v) * sc + off);
          else spf.signedInts.push_back(v);
        } else {
          uint64_t v = 0;
          if (f.size == 1) { uint8_t uv = 0; std::memcpy(&uv, ptr, 1); v = uv; }
          else if (f.size == 2) { uint16_t uv = 0; std::memcpy(&uv, ptr, 2); v = uv; }
          else if (f.size == 4) { uint32_t uv = 0; std::memcpy(&uv, ptr, 4); v = uv; }
          else if (f.size == 8) { std::memcpy(&v, ptr, 8); }
          if (f.scaled) spf.floats.push_back(static_cast<double>(v) * sc + off);
          else spf.unsignedInts.push_back(v);
        }
      }
      out.fields.push_back(std::move(spf));
      extraOff += fieldBytes;
    }
  }

  for (size_t i = 0; i < layout.fields.size(); ++i) {
    const io::PcdField& f = layout.fields[i];
    if (f.isPadding() || f.count == 0) continue;
    const int idx = static_cast<int>(i);
    if (idx == layout.x || idx == layout.y || idx == layout.z || idx == layout.intensity ||
        idx == layout.color || idx == layout.red || idx == layout.green || idx == layout.blue ||
        idx == layout.label) {
      continue;
    }
    SourcePointField sf;
    sf.name = f.name;
    sf.typeChar = f.typeChar;
    sf.count = f.count;
    const uint8_t* base = fieldPtr(idx);
    if (io::isFloatType(f.type)) {
      sf.floats.reserve(f.count);
      for (uint32_t c = 0; c < f.count; ++c) {
        sf.floats.push_back(io::loadAsDouble(base + uint64_t{c} * f.size, f.type));
      }
    } else if (io::isSignedInteger(f.type)) {
      sf.signedInts.reserve(f.count);
      for (uint32_t c = 0; c < f.count; ++c) {
        sf.signedInts.push_back(loadAsInt64(base + uint64_t{c} * f.size, f.type));
      }
    } else {
      sf.unsignedInts.reserve(f.count);
      for (uint32_t c = 0; c < f.count; ++c) {
        sf.unsignedInts.push_back(loadAsUInt64(base + uint64_t{c} * f.size, f.type));
      }
    }
    out.fields.push_back(std::move(sf));
  }
}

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

io::ReadError Dataset::readPointRecord(uint64_t recordIndex, SourcePointRecord& out,
                                       const io::ReadControl& control, int lasRgbShift) const {
  const io::PcdHeader& layout = header_.layout;
  if (recordIndex >= layout.pointCount) {
    return io::ReadError::make(io::ReadErrorCode::Internal, "recordIndex");
  }
  if (header_.compressed()) return io::ReadError::make(io::ReadErrorCode::LazUnsupported);

  // Fast path: uncompressed binary LAS or binary PCD reads only the single
  // record via pread() without scanning the file.
  if (header_.format == io::CloudFormat::Las || layout.format == io::PcdDataFormat::Binary) {
    if (layout.recordBytes == 0 ||
        recordIndex > (std::numeric_limits<uint64_t>::max() - layout.dataOffset) / layout.recordBytes) {
      return io::ReadError::make(io::ReadErrorCode::Internal, "record offset overflow");
    }
    const uint64_t offset = layout.dataOffset + recordIndex * layout.recordBytes;
    io::ReadError err;
    const io::FileRevision before = io::statRevision(path_, err);
    if (!err.ok()) return err;
    if (before != header_.revision()) return io::ReadError::make(io::ReadErrorCode::Stale);
    if (offset + layout.recordBytes > before.size) {
      return io::ReadError::make(io::ReadErrorCode::Truncated);
    }

    io::ReadOnlyFile file;
    if (err = file.open(path_); !err.ok()) return err;
    std::vector<uint8_t> record(static_cast<size_t>(layout.recordBytes));
    const size_t got = file.readAt(offset, record.data(), record.size(), err);
    if (!err.ok()) return err;
    if (got != record.size()) return io::ReadError::make(io::ReadErrorCode::Truncated);

    const io::FileRevision after = io::statRevision(path_, err);
    if (!err.ok()) return err;
    if (after != header_.revision()) return io::ReadError::make(io::ReadErrorCode::Stale);

    extractPointRecord(
        header_, recordIndex,
        [&](int fieldIndex) noexcept { return record.data() + layout.fields[static_cast<size_t>(fieldIndex)].recordOffset; },
        record.data(), record.size(), out, lasRgbShift);
    return {};
  }

  // Fallback for ASCII and binary_compressed PCD: stream until recordIndex.
  std::vector<bool> needed(layout.fields.size(), false);
  for (size_t i = 0; i < layout.fields.size(); ++i) {
    if (!layout.fields[i].isPadding() && layout.fields[i].count > 0) needed[i] = true;
  }
  io::RecordReader reader(layout, std::move(needed), control);
  if (io::ReadError e = reader.open(path_); !e.ok()) return e;
  io::RecordBatch batch;
  bool found = false;
  while (reader.next(batch)) {
    if (recordIndex >= batch.first && recordIndex < batch.first + batch.count) {
      const auto k = static_cast<size_t>(recordIndex - batch.first);
      extractPointRecord(
          header_, recordIndex,
          [&](int fieldIndex) noexcept { return batch.at(fieldIndex, k); },
          nullptr, 0, out, lasRgbShift);
      found = true;
      break;
    }
  }
  if (!reader.error().ok()) return reader.error();
  if (io::ReadError e = reader.finish(); !e.ok()) return e;
  return found ? io::ReadError{} : io::ReadError::make(io::ReadErrorCode::Truncated);
}

}  // namespace pointloom
