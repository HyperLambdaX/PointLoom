#include "io/PcdHeader.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <string_view>

#include "fast_float/fast_float.h"

namespace pointloom::io {
namespace {

bool isBlank(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

std::vector<std::string_view> tokenize(std::string_view line) {
  std::vector<std::string_view> out;
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && isBlank(line[i])) ++i;
    if (i >= line.size()) break;
    size_t j = i;
    while (j < line.size() && !isBlank(line[j])) ++j;
    out.push_back(line.substr(i, j - i));
    i = j;
  }
  return out;
}

bool parseU64(std::string_view token, uint64_t& out) noexcept {
  if (token.empty()) return false;
  const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), out);
  return ec == std::errc() && ptr == token.data() + token.size();
}

bool parseF64(std::string_view token, double& out) noexcept {
  if (token.empty()) return false;
  const auto r = fast_float::from_chars(token.data(), token.data() + token.size(), out);
  return r.ec == std::errc() && r.ptr == token.data() + token.size();
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i], cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool looksLikeKeyword(std::string_view token) noexcept {
  if (token.empty()) return false;
  const auto alpha = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  if (!alpha(token[0])) return false;
  return std::all_of(token.begin(), token.end(),
                     [&](char c) { return alpha(c) || digit(c) || c == '_' || c == '-' || c == '.'; });
}

/// Control bytes (other than tab and CR) never appear in a text header; they
/// mean this is not a PCD file (or the header is damaged).
bool hasControlBytes(std::string_view line) noexcept {
  return std::any_of(line.begin(), line.end(), [](char ch) {
    const auto c = static_cast<unsigned char>(ch);
    return (c < 0x20 && c != '\t' && c != '\r' && c != '\v' && c != '\f') || c == 0x7F;
  });
}

bool scalarTypeFor(char typeChar, uint64_t size, ScalarType& out) noexcept {
  switch (typeChar) {
    case 'I':
      if (size == 1) out = ScalarType::Int8;
      else if (size == 2) out = ScalarType::Int16;
      else if (size == 4) out = ScalarType::Int32;
      else if (size == 8) out = ScalarType::Int64;
      else return false;
      return true;
    case 'U':
      if (size == 1) out = ScalarType::UInt8;
      else if (size == 2) out = ScalarType::UInt16;
      else if (size == 4) out = ScalarType::UInt32;
      else if (size == 8) out = ScalarType::UInt64;
      else return false;
      return true;
    case 'F':
      if (size == 4) out = ScalarType::Float32;
      else if (size == 8) out = ScalarType::Float64;
      else return false;
      return true;
    default: return false;
  }
}

uint32_t loadU32(const char* p) noexcept {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

struct RawHeader {
  bool hasVersion = false, hasFields = false, hasSize = false, hasType = false, hasCount = false;
  bool hasWidth = false, hasHeight = false, hasViewpoint = false, hasPoints = false, hasData = false;
  std::string version;
  std::vector<std::string_view> fields, sizes, types, counts;
  uint64_t width = 0, height = 0, points = 0;
  std::array<double, 7> viewpoint{0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0};
  PcdDataFormat format = PcdDataFormat::Ascii;
  uint64_t dataOffset = 0;
  uint64_t dataLine = 0;
  // Line numbers, for errors and warnings.
  uint64_t fieldsLine = 0, sizeLine = 0, typeLine = 0, countLine = 0;
};

ReadError fail(ReadErrorCode code, std::string_view token, uint64_t line = 0) {
  return ReadError::make(code, std::string(token), line);
}

/// Applies one non-comment header line. Returns an error or None.
ReadError applyLine(RawHeader& raw, const std::vector<std::string_view>& tok, uint64_t line,
                    std::vector<HeaderWarning>& warnings) {
  const std::string_view kw = tok[0];
  auto values = [&] { return std::vector<std::string_view>(tok.begin() + 1, tok.end()); };
  auto once = [&](bool& seen) -> bool {
    if (seen) return false;
    seen = true;
    return true;
  };
  auto single = [&](bool& seen, uint64_t& value) -> ReadError {
    if (!once(seen)) return fail(ReadErrorCode::InvalidHeader, kw, line);
    if (tok.size() != 2 || !parseU64(tok[1], value)) return fail(ReadErrorCode::InvalidHeader, kw, line);
    return {};
  };

  if (kw == "VERSION") {
    if (!once(raw.hasVersion)) return fail(ReadErrorCode::InvalidHeader, kw, line);
    if (tok.size() >= 2) raw.version = std::string(tok[1]);
    return {};
  }
  if (kw == "FIELDS" || kw == "COLUMNS") {
    if (!once(raw.hasFields) || tok.size() < 2) return fail(ReadErrorCode::InvalidHeader, kw, line);
    raw.fields = values();
    raw.fieldsLine = line;
    return {};
  }
  if (kw == "SIZE") {
    if (!once(raw.hasSize) || tok.size() < 2) return fail(ReadErrorCode::InvalidHeader, kw, line);
    raw.sizes = values();
    raw.sizeLine = line;
    return {};
  }
  if (kw == "TYPE") {
    if (!once(raw.hasType) || tok.size() < 2) return fail(ReadErrorCode::InvalidHeader, kw, line);
    raw.types = values();
    raw.typeLine = line;
    return {};
  }
  if (kw == "COUNT") {
    if (!once(raw.hasCount) || tok.size() < 2) return fail(ReadErrorCode::InvalidHeader, kw, line);
    raw.counts = values();
    raw.countLine = line;
    return {};
  }
  if (kw == "WIDTH") return single(raw.hasWidth, raw.width);
  if (kw == "HEIGHT") return single(raw.hasHeight, raw.height);
  if (kw == "POINTS") return single(raw.hasPoints, raw.points);
  if (kw == "VIEWPOINT") {
    if (!once(raw.hasViewpoint) || tok.size() != 8) return fail(ReadErrorCode::InvalidHeader, kw, line);
    for (size_t i = 0; i < 7; ++i) {
      if (!parseF64(tok[i + 1], raw.viewpoint[i])) return fail(ReadErrorCode::InvalidHeader, kw, line);
    }
    return {};
  }
  if (kw == "DATA") {
    if (tok.size() != 2) return fail(ReadErrorCode::InvalidHeader, kw, line);
    if (tok[1] == "ascii") raw.format = PcdDataFormat::Ascii;
    else if (tok[1] == "binary") raw.format = PcdDataFormat::Binary;
    else if (tok[1] == "binary_compressed") raw.format = PcdDataFormat::BinaryCompressed;
    else return fail(ReadErrorCode::UnsupportedDataFormat, tok[1], line);
    raw.hasData = true;
    return {};
  }
  if (!looksLikeKeyword(kw)) return fail(ReadErrorCode::InvalidHeader, kw, line);
  warnings.push_back(HeaderWarning{HeaderWarningCode::UnknownKeyword, line, std::string(kw)});
  return {};
}

int findRoleField(const std::vector<PcdField>& fields, std::string_view name) {
  for (size_t i = 0; i < fields.size(); ++i) {
    if (!fields[i].isPadding() && equalsIgnoreCase(fields[i].name, name)) return static_cast<int>(i);
  }
  return -1;
}

ReadError resolveRoles(PcdHeader& h) {
  auto& f = h.fields;
  auto coordinate = [&](std::string_view name, FieldRole role, int& index) -> ReadError {
    index = findRoleField(f, name);
    if (index < 0 || f[static_cast<size_t>(index)].count != 1) {
      index = -1;
      return fail(ReadErrorCode::MissingCoordinates, name);
    }
    f[static_cast<size_t>(index)].role = role;
    return {};
  };
  if (ReadError e = coordinate("x", FieldRole::X, h.x); !e.ok()) return e;
  if (ReadError e = coordinate("y", FieldRole::Y, h.y); !e.ok()) return e;
  if (ReadError e = coordinate("z", FieldRole::Z, h.z); !e.ok()) return e;

  auto ignored = [&](int index) {
    h.warnings.push_back(HeaderWarning{HeaderWarningCode::FieldRoleIgnored, 0, f[static_cast<size_t>(index)].name});
  };

  // Intensity: intensity > i > reflectance; any numeric type, COUNT 1.
  for (std::string_view name : {"intensity", "i", "reflectance"}) {
    const int idx = findRoleField(f, name);
    if (idx < 0) continue;
    if (f[static_cast<size_t>(idx)].count != 1) {
      ignored(idx);
      continue;
    }
    h.intensity = idx;
    f[static_cast<size_t>(idx)].role = FieldRole::Intensity;
    break;
  }

  // Colour: rgba > rgb > separate r, g, b (U1 each).
  for (std::string_view name : {"rgba", "rgb"}) {
    const int idx = findRoleField(f, name);
    if (idx < 0) continue;
    const PcdField& field = f[static_cast<size_t>(idx)];
    if (field.count != 1 || field.size != 4) {
      ignored(idx);
      continue;
    }
    h.color = idx;
    h.colorSource = name == "rgba" ? ColorSource::Rgba : ColorSource::Rgb;
    f[static_cast<size_t>(idx)].role = name == "rgba" ? FieldRole::Rgba : FieldRole::Rgb;
    break;
  }
  if (h.colorSource == ColorSource::None) {
    const int r = findRoleField(f, "r"), g = findRoleField(f, "g"), b = findRoleField(f, "b");
    if (r >= 0 && g >= 0 && b >= 0) {
      const auto u1 = [&](int idx) {
        const PcdField& field = f[static_cast<size_t>(idx)];
        return field.count == 1 && field.type == ScalarType::UInt8;
      };
      if (u1(r) && u1(g) && u1(b)) {
        h.colorSource = ColorSource::SeparateRgb;
        h.red = r;
        h.green = g;
        h.blue = b;
        f[static_cast<size_t>(r)].role = FieldRole::Red;
        f[static_cast<size_t>(g)].role = FieldRole::Green;
        f[static_cast<size_t>(b)].role = FieldRole::Blue;
      } else {
        for (int idx : {r, g, b}) {
          if (!u1(idx)) ignored(idx);
        }
      }
    }
  }

  // Category: label > classification > class; any numeric type, COUNT 1.
  for (std::string_view name : {"label", "classification", "class"}) {
    const int idx = findRoleField(f, name);
    if (idx < 0) continue;
    if (f[static_cast<size_t>(idx)].count != 1) {
      ignored(idx);
      continue;
    }
    h.label = idx;
    f[static_cast<size_t>(idx)].role = FieldRole::Label;
    break;
  }

  for (PcdField& field : f) {
    if (field.isPadding()) field.role = FieldRole::Padding;
  }
  return {};
}

ReadError buildFields(const RawHeader& raw, PcdHeader& h) {
  if (!raw.hasFields) return fail(ReadErrorCode::InvalidHeader, "FIELDS");
  if (!raw.hasSize) return fail(ReadErrorCode::InvalidHeader, "SIZE");
  if (!raw.hasType) return fail(ReadErrorCode::InvalidHeader, "TYPE");
  const size_t n = raw.fields.size();
  if (n > kMaxFields) return fail(ReadErrorCode::TooLarge, "FIELDS", raw.fieldsLine);
  if (raw.sizes.size() != n) return fail(ReadErrorCode::InvalidHeader, "SIZE", raw.sizeLine);
  if (raw.types.size() != n) return fail(ReadErrorCode::InvalidHeader, "TYPE", raw.typeLine);
  if (raw.hasCount && raw.counts.size() != n) return fail(ReadErrorCode::InvalidHeader, "COUNT", raw.countLine);

  h.fields.clear();
  h.fields.reserve(n);
  uint64_t offset = 0;
  uint64_t packed = 0;
  for (size_t i = 0; i < n; ++i) {
    PcdField field;
    field.name = std::string(raw.fields[i]);
    uint64_t size = 0;
    if (!parseU64(raw.sizes[i], size)) return fail(ReadErrorCode::InvalidHeader, "SIZE", raw.sizeLine);
    if (raw.types[i].size() != 1) return fail(ReadErrorCode::InvalidHeader, "TYPE", raw.typeLine);
    uint64_t count = 1;
    if (raw.hasCount && !parseU64(raw.counts[i], count)) {
      return fail(ReadErrorCode::InvalidHeader, "COUNT", raw.countLine);
    }
    if (count == 0) {
      // As in PCL: a field with COUNT 0 holds no data and is dropped. Without
      // x, y or z the cloud cannot be displayed.
      if (equalsIgnoreCase(field.name, "x") || equalsIgnoreCase(field.name, "y") || equalsIgnoreCase(field.name, "z")) {
        return fail(ReadErrorCode::MissingCoordinates, field.name, raw.countLine);
      }
      h.warnings.push_back(HeaderWarning{HeaderWarningCode::FieldDropped, raw.countLine, field.name});
      continue;
    }
    const char typeChar = raw.types[i][0];
    if (!scalarTypeFor(typeChar, size, field.type)) {
      return fail(ReadErrorCode::UnsupportedFieldType, field.name, raw.typeLine);
    }
    field.typeChar = typeChar;
    field.size = static_cast<uint32_t>(size);
    if (count > kMaxRecordBytes) return fail(ReadErrorCode::TooLarge, field.name, raw.countLine);
    field.count = static_cast<uint32_t>(count);
    field.recordOffset = offset;
    offset += field.elementBytes();  // bounded: count <= 2^20, size <= 8, n <= 4096
    if (offset > kMaxRecordBytes) return fail(ReadErrorCode::TooLarge, field.name);
    if (!field.isPadding()) packed += field.elementBytes();
    h.fields.push_back(std::move(field));
  }
  h.recordBytes = offset;
  h.packedBytes = packed;

  // Duplicate names (padding excluded): roles and lookups use the first one.
  for (size_t i = 0; i < h.fields.size(); ++i) {
    if (h.fields[i].isPadding()) continue;
    for (size_t j = 0; j < i; ++j) {
      if (h.fields[j].name == h.fields[i].name) {
        h.warnings.push_back(HeaderWarning{HeaderWarningCode::DuplicateFieldName, 0, h.fields[i].name});
        break;
      }
    }
  }
  return {};
}

ReadError resolvePointCount(const RawHeader& raw, PcdHeader& h) {
  if (raw.hasWidth) {
    const uint64_t height = raw.hasHeight ? raw.height : 1;
    uint64_t n = 0;
    if (__builtin_mul_overflow(raw.width, height, &n)) return fail(ReadErrorCode::TooLarge, "WIDTH");
    if (raw.hasPoints && raw.points != n) return fail(ReadErrorCode::PointCountMismatch, "POINTS");
    h.width = raw.width;
    h.height = height;
    h.pointCount = n;
  } else if (raw.hasHeight) {
    // PCL: HEIGHT without WIDTH is an error unless the cloud is empty.
    if (!(raw.hasPoints && raw.points == 0)) return fail(ReadErrorCode::InvalidHeader, "WIDTH");
    h.width = 0;
    h.height = raw.height;
    h.pointCount = 0;
  } else if (raw.hasPoints) {
    // Old files without WIDTH / HEIGHT: unorganized.
    h.width = raw.points;
    h.height = 1;
    h.pointCount = raw.points;
  } else {
    return fail(ReadErrorCode::InvalidHeader, "POINTS");
  }
  if (h.pointCount > kMaxCloudPoints) return fail(ReadErrorCode::TooLarge, "POINTS");
  return {};
}

}  // namespace

HeaderParseResult parsePcdHeader(const char* data, size_t length, uint64_t fileSize) {
  HeaderParseResult result;
  RawHeader raw;
  PcdHeader& h = result.header;

  size_t pos = 0;
  uint64_t lineNo = 0;
  while (!raw.hasData) {
    if (pos >= kMaxHeaderBytes) {
      result.error = fail(ReadErrorCode::TooLarge, "header");
      return result;
    }
    const void* nl = pos < length ? std::memchr(data + pos, '\n', length - pos) : nullptr;
    size_t lineEnd = 0;
    size_t next = 0;
    if (nl != nullptr) {
      lineEnd = static_cast<size_t>(static_cast<const char*>(nl) - data);
      next = lineEnd + 1;
    } else if (length < fileSize) {
      if (length >= kMaxHeaderBytes) {
        result.error = fail(ReadErrorCode::TooLarge, "header");
      } else {
        result.needMoreData = true;
      }
      return result;
    } else if (pos < length) {
      lineEnd = length;  // last line of the file without a newline
      next = length;
    } else {
      result.error = fail(ReadErrorCode::InvalidHeader, "DATA");  // no DATA line
      return result;
    }

    ++lineNo;
    const std::string_view line(data + pos, lineEnd - pos);
    pos = next;
    if (hasControlBytes(line)) {
      result.error = fail(ReadErrorCode::InvalidHeader, "", lineNo);
      return result;
    }
    const std::vector<std::string_view> tok = tokenize(line);
    if (tok.empty() || tok[0][0] == '#') continue;
    if (ReadError e = applyLine(raw, tok, lineNo, h.warnings); !e.ok()) {
      result.error = std::move(e);
      return result;
    }
    if (raw.hasData) {
      raw.dataOffset = next;
      raw.dataLine = lineNo;
    }
  }

  h.version = raw.version;
  h.viewpoint = raw.viewpoint;
  h.format = raw.format;
  h.dataOffset = raw.dataOffset;
  h.headerLines = raw.dataLine;

  if (ReadError e = buildFields(raw, h); !e.ok()) {
    result.error = std::move(e);
    return result;
  }
  if (ReadError e = resolvePointCount(raw, h); !e.ok()) {
    result.error = std::move(e);
    return result;
  }
  if (ReadError e = resolveRoles(h); !e.ok()) {
    result.error = std::move(e);
    return result;
  }

  // The data area must be able to hold what the header promises.
  const uint64_t available = fileSize > h.dataOffset ? fileSize - h.dataOffset : 0;
  switch (h.format) {
    case PcdDataFormat::Binary: {
      uint64_t need = 0;
      if (__builtin_mul_overflow(h.pointCount, h.recordBytes, &need)) {
        result.error = fail(ReadErrorCode::TooLarge, "POINTS");
        return result;
      }
      if (need > available) {
        result.error = fail(ReadErrorCode::Truncated, "");
        result.error.offset = fileSize;
      }
      break;
    }
    case PcdDataFormat::Ascii: {
      // Every value takes at least one character plus a separator, so the
      // file bounds the point count (and the buffers a caller allocates).
      uint64_t tokens = 0;
      for (const PcdField& field : h.fields) {
        if (!field.isPadding()) tokens += field.count;
      }
      uint64_t minBytes = 0;
      if (__builtin_mul_overflow(h.pointCount, 2 * tokens, &minBytes) || (minBytes > 0 && minBytes - 1 > available)) {
        result.error = fail(ReadErrorCode::Truncated, "");
        result.error.offset = fileSize;
      }
      break;
    }
    case PcdDataFormat::BinaryCompressed: {
      if (h.pointCount == 0 && available < 8) break;  // empty cloud without size words
      if (available < 8) {
        result.error = fail(ReadErrorCode::Truncated, "");
        result.error.offset = fileSize;
        return result;
      }
      if (h.dataOffset + 8 > length) {
        result.needMoreData = true;
        return result;
      }
      h.compressedBytes = loadU32(data + h.dataOffset);
      h.uncompressedBytes = loadU32(data + h.dataOffset + 4);
      uint64_t expected = 0;
      if (__builtin_mul_overflow(h.pointCount, h.packedBytes, &expected) || expected != h.uncompressedBytes) {
        result.error = fail(ReadErrorCode::CorruptData, "uncompressed size");
        result.error.offset = h.dataOffset + 4;
        return result;
      }
      if (h.compressedBytes > available - 8) {
        result.error = fail(ReadErrorCode::Truncated, "");
        result.error.offset = fileSize;
        return result;
      }
      // One 3-byte LZF back reference expands to at most 264 bytes.
      if (uint64_t{h.uncompressedBytes} > uint64_t{h.compressedBytes} * 88 + 8) {
        result.error = fail(ReadErrorCode::CorruptData, "compressed size");
        result.error.offset = h.dataOffset;
        return result;
      }
      if (h.pointCount > 0 && h.compressedBytes == 0) {
        result.error = fail(ReadErrorCode::CorruptData, "compressed size");
        result.error.offset = h.dataOffset;
        return result;
      }
      uint64_t plane = 0;
      for (PcdField& field : h.fields) {
        if (field.isPadding()) continue;
        field.planeOffset = plane;
        plane += h.pointCount * field.elementBytes();  // bounded by the 32-bit size checked above
      }
      break;
    }
  }
  return result;
}

ReadError readPcdHeader(const std::filesystem::path& path, PcdHeader& out) {
  ReadError error;
  const FileRevision revision = statRevision(path, error);
  if (!error.ok()) return error;
  // Callers keep the revision of failed reads too (SPEC 8.3: retry a failed
  // file only after it changed).
  out = PcdHeader{};
  out.revision = revision;
  ReadOnlyFile file;
  if (ReadError e = file.open(path); !e.ok()) return e;

  constexpr uint64_t kFirstRead = 16 * 1024;
  uint64_t want = std::min(revision.size, kFirstRead);
  std::vector<char> buffer;
  for (int attempt = 0; attempt < 2; ++attempt) {
    buffer.resize(static_cast<size_t>(want));
    const size_t got = file.readAt(0, buffer.data(), buffer.size(), error);
    if (!error.ok()) return error;
    if (got < want) return ReadError::make(ReadErrorCode::Stale);  // shrank since stat()
    HeaderParseResult r = parsePcdHeader(buffer.data(), got, revision.size);
    if (!r.needMoreData) {
      if (!r.error.ok()) return r.error;
      out = std::move(r.header);
      out.revision = revision;
      return {};
    }
    want = std::min(revision.size, kMaxHeaderBytes + 8);
  }
  return ReadError::make(ReadErrorCode::TooLarge, "header");
}

}  // namespace pointloom::io
