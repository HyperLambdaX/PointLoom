#include "io/LasHeader.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "io/FileAccess.hpp"

namespace pointloom::io {
namespace {

constexpr size_t kVlrHeaderBytes = 54;
constexpr size_t kEvlrHeaderBytes = 60;
constexpr size_t kExtraBytesDescriptor = 192;
constexpr uint64_t kFirstRead = 64 * 1024;
constexpr uint16_t kGlobalEncodingWkt = 0x10;

template <typename T>
T load(const uint8_t* p) noexcept {
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}

/// A fixed-size character field: up to the first NUL, trailing spaces removed.
std::string fixedString(const uint8_t* p, size_t n) {
  size_t len = 0;
  while (len < n && p[len] != 0) ++len;
  while (len > 0 && p[len - 1] == ' ') --len;
  return std::string(reinterpret_cast<const char*>(p), len);
}

ReadError fail(ReadErrorCode code, std::string token = {}, uint64_t offset = 0) {
  ReadError e = ReadError::make(code, std::move(token));
  e.offset = offset;
  return e;
}

void warn(CloudHeader& h, HeaderWarningCode code, std::string token) {
  HeaderWarning w;
  w.code = code;
  w.token = std::move(token);
  h.layout.warnings.push_back(std::move(w));
}

uint8_t highestPointFormat(uint8_t minor) noexcept { return minor <= 2 ? 3 : minor == 3 ? 5 : 10; }

bool hasGpsTime(uint8_t pf) noexcept { return pf == 1 || pf >= 3; }
/// Byte offset of red in the record, 0 without colours.
uint32_t rgbOffset(uint8_t pf) noexcept {
  switch (pf) {
    case 2: return 20;
    case 3:
    case 5: return 28;
    case 7:
    case 8:
    case 10: return 30;
    default: return 0;
  }
}

void addStandardFields(uint8_t pf, std::vector<FieldDescription>& f) {
  auto add = [&](const char* name, char type, uint32_t size, uint32_t bits = 0) {
    f.push_back(FieldDescription{name, type, size, 1, bits});
  };
  add("X", 'I', 4);
  add("Y", 'I', 4);
  add("Z", 'I', 4);
  add("intensity", 'U', 2);
  if (pf < 6) {
    add("return number", 'U', 0, 3);
    add("number of returns", 'U', 0, 3);
    add("scan direction flag", 'U', 0, 1);
    add("edge of flight line", 'U', 0, 1);
    add("classification", 'U', 0, 5);
    add("synthetic", 'U', 0, 1);
    add("key-point", 'U', 0, 1);
    add("withheld", 'U', 0, 1);
    add("scan angle rank", 'I', 1);
    add("user data", 'U', 1);
    add("point source ID", 'U', 2);
    if (hasGpsTime(pf)) add("GPS time", 'F', 8);
  } else {
    add("return number", 'U', 0, 4);
    add("number of returns", 'U', 0, 4);
    add("synthetic", 'U', 0, 1);
    add("key-point", 'U', 0, 1);
    add("withheld", 'U', 0, 1);
    add("overlap", 'U', 0, 1);
    add("scanner channel", 'U', 0, 2);
    add("scan direction flag", 'U', 0, 1);
    add("edge of flight line", 'U', 0, 1);
    add("classification", 'U', 1);
    add("user data", 'U', 1);
    add("scan angle", 'I', 2);
    add("point source ID", 'U', 2);
    add("GPS time", 'F', 8);
  }
  if (rgbOffset(pf) != 0) {
    add("red", 'U', 2);
    add("green", 'U', 2);
    add("blue", 'U', 2);
  }
  if (pf == 8 || pf == 10) add("NIR", 'U', 2);
  if (pf == 4 || pf == 5 || pf == 9 || pf == 10) {
    add("wave packet descriptor index", 'U', 1);
    add("byte offset to waveform data", 'U', 8);
    add("waveform packet size", 'U', 4);
    add("return point waveform location", 'F', 4);
    add("x(t)", 'F', 4);
    add("y(t)", 'F', 4);
    add("z(t)", 'F', 4);
  }
}

/// The extra bytes as the Extra Bytes VLR names them; false when the VLR does
/// not account for exactly `extraBytes` bytes.
bool describeExtraBytes(const std::vector<uint8_t>& vlr, uint32_t extraBytes, std::vector<FieldDescription>& out) {
  if (vlr.empty() || vlr.size() % kExtraBytesDescriptor != 0) return false;
  std::vector<FieldDescription> fields;
  uint64_t total = 0;
  for (size_t i = 0; i < vlr.size(); i += kExtraBytesDescriptor) {
    const uint8_t* d = vlr.data() + i;
    const uint8_t type = d[2];
    const uint8_t options = d[3];
    FieldDescription f;
    f.name = fixedString(d + 4, 32);
    if (f.name.empty()) f.name = "extra";
    if (type == 0) {  // undocumented: `options` bytes
      if (options == 0) return false;
      f.typeChar = 'U';
      f.size = 1;
      f.count = options;
    } else if (type <= 30) {
      const uint8_t base = static_cast<uint8_t>((type - 1) % 10 + 1);  // 11-30: deprecated 2- and 3-element arrays
      static constexpr char kTypes[] = {'U', 'I', 'U', 'I', 'U', 'I', 'U', 'I', 'F', 'F'};
      static constexpr uint32_t kSizes[] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
      f.typeChar = kTypes[base - 1];
      f.size = kSizes[base - 1];
      f.count = type <= 10 ? 1 : type <= 20 ? 2 : 3;
      const bool hasScale = (options & 0x08u) != 0;
      const bool hasOffset = (options & 0x10u) != 0;
      if (hasScale || hasOffset) {
        f.scaled = true;
        for (uint32_t c = 0; c < f.count && c < 3; ++c) {
          if (hasScale) std::memcpy(&f.scale[c], d + 112 + c * 8, 8);
          if (hasOffset) std::memcpy(&f.offset[c], d + 136 + c * 8, 8);
        }
      }
    } else {
      return false;
    }
    total += uint64_t{f.size} * f.count;
    fields.push_back(std::move(f));
  }
  if (total != extraBytes) return false;
  out.insert(out.end(), fields.begin(), fields.end());
  return true;
}

int addLayoutField(PcdHeader& layout, const char* name, char typeChar, ScalarType type, uint64_t offset,
                   FieldRole role) {
  PcdField f;
  f.name = name;
  f.typeChar = typeChar;
  f.size = scalarSize(type);
  f.count = 1;
  f.type = type;
  f.recordOffset = offset;
  f.role = role;
  layout.fields.push_back(std::move(f));
  return static_cast<int>(layout.fields.size() - 1);
}

/// The point records as binary records with display roles (CloudHeader::layout).
void buildLayout(CloudHeader& h, const LasInfo& info, uint64_t count) {
  PcdHeader& L = h.layout;
  const uint8_t pf = info.pointFormat;
  L.format = PcdDataFormat::Binary;
  L.width = count;
  L.height = 1;
  L.pointCount = count;
  L.dataOffset = info.offsetToPointData;
  L.recordBytes = info.recordLength;
  L.packedBytes = info.recordLength;
  L.x = addLayoutField(L, "X", 'I', ScalarType::Int32, 0, FieldRole::X);
  L.y = addLayoutField(L, "Y", 'I', ScalarType::Int32, 4, FieldRole::Y);
  L.z = addLayoutField(L, "Z", 'I', ScalarType::Int32, 8, FieldRole::Z);
  L.intensity = addLayoutField(L, "intensity", 'U', ScalarType::UInt16, 12, FieldRole::Intensity);
  if (pf < 6) {
    L.label = addLayoutField(L, "classification", 'U', ScalarType::UInt8, 15, FieldRole::Label);
    h.labelMask = 0x1F;
    h.withheldField = L.label;
    h.withheldMask = 0x80;
  } else {
    h.withheldField = addLayoutField(L, "classification flags", 'U', ScalarType::UInt8, 15, FieldRole::None);
    h.withheldMask = 0x04;
    L.label = addLayoutField(L, "classification", 'U', ScalarType::UInt8, 16, FieldRole::Label);
    h.labelMask = 0xFF;
  }
  if (const uint32_t rgb = rgbOffset(pf); rgb != 0) {
    L.red = addLayoutField(L, "red", 'U', ScalarType::UInt16, rgb, FieldRole::Red);
    L.green = addLayoutField(L, "green", 'U', ScalarType::UInt16, rgb + 2, FieldRole::Green);
    L.blue = addLayoutField(L, "blue", 'U', ScalarType::UInt16, rgb + 4, FieldRole::Blue);
    L.colorSource = ColorSource::Rgb16;
  }
  h.scale = info.scale;
  h.offset = info.offset;
  h.scaled = true;
}

/// Keeps the first record of each kind (VLRs come before EVLRs).
void keepRecord(LasCrsRecords& records, uint16_t recordId, const uint8_t* payload, size_t bytes) {
  const char* text = reinterpret_cast<const char*>(payload);
  if (recordId == 34735 && !records.hasGeoKeys) {
    records.geoKeys.assign(payload, payload + bytes);
    records.hasGeoKeys = true;
  } else if (recordId == 34736 && !records.hasGeoDoubles) {
    records.geoDoubles.assign(payload, payload + bytes);
    records.hasGeoDoubles = true;
  } else if (recordId == 34737 && !records.hasGeoAscii) {
    records.geoAscii.assign(text, bytes);
    records.hasGeoAscii = true;
  } else if (recordId == 2112 && !records.hasWkt) {
    records.wkt.assign(text, bytes);
    records.hasWkt = true;
  }
}

bool isCrsRecord(uint16_t recordId) noexcept {
  return recordId == 34735 || recordId == 34736 || recordId == 34737 || recordId == 2112;
}

}  // namespace

uint16_t lasStandardRecordLength(uint8_t pointFormat) noexcept {
  static constexpr uint16_t kLengths[] = {20, 28, 26, 34, 57, 63, 30, 36, 38, 59, 67};
  return pointFormat <= 10 ? kLengths[pointFormat] : 0;
}

LasParseResult parseLasHeader(const uint8_t* d, size_t length, uint64_t fileSize) {
  LasParseResult r;
  CloudHeader& h = r.header;
  h.format = CloudFormat::Las;
  if (length < 4 || std::memcmp(d, "LASF", 4) != 0) {
    r.error = fail(ReadErrorCode::NotLas);
    return r;
  }
  if (length < 26) {
    r.error = fail(ReadErrorCode::Truncated, {}, fileSize);
    return r;
  }
  LasInfo info;
  info.versionMajor = d[24];
  info.versionMinor = d[25];
  if (info.versionMajor != 1 || info.versionMinor < 2 || info.versionMinor > 4) {
    r.error = fail(ReadErrorCode::UnsupportedVersion,
                   std::to_string(info.versionMajor) + "." + std::to_string(info.versionMinor));
    return r;
  }
  const uint16_t required = info.versionMinor == 2 ? kLas12HeaderSize
                            : info.versionMinor == 3 ? kLas13HeaderSize
                                                     : kLas14HeaderSize;
  if (length < required) {
    if (fileSize > length) {
      r.needBytes = std::min<uint64_t>(fileSize, required);
    } else {
      r.error = fail(ReadErrorCode::Truncated, {}, fileSize);
    }
    return r;
  }
  info.fileSourceId = load<uint16_t>(d + 4);
  info.globalEncoding = load<uint16_t>(d + 6);
  info.systemIdentifier = fixedString(d + 26, 32);
  info.generatingSoftware = fixedString(d + 58, 32);
  info.creationDay = load<uint16_t>(d + 90);
  info.creationYear = load<uint16_t>(d + 92);
  info.headerSize = load<uint16_t>(d + 94);
  info.offsetToPointData = load<uint32_t>(d + 96);
  info.vlrCount = load<uint32_t>(d + 100);
  const uint8_t formatByte = d[104];
  info.recordLength = load<uint16_t>(d + 105);
  const uint32_t legacyCount = load<uint32_t>(d + 107);
  info.scale = Vec3d{load<double>(d + 131), load<double>(d + 139), load<double>(d + 147)};
  info.offset = Vec3d{load<double>(d + 155), load<double>(d + 163), load<double>(d + 171)};
  info.headerMax = Vec3d{load<double>(d + 179), load<double>(d + 195), load<double>(d + 211)};
  info.headerMin = Vec3d{load<double>(d + 187), load<double>(d + 203), load<double>(d + 219)};

  if (info.headerSize < required) {
    r.error = fail(ReadErrorCode::InvalidHeader, "header size", 94);
    return r;
  }
  info.compressed = (formatByte & 0xC0) != 0;
  info.pointFormat = formatByte & 0x3F;
  if (info.pointFormat > 10) {
    r.error = fail(ReadErrorCode::UnsupportedPointFormat, std::to_string(info.pointFormat), 104);
    return r;
  }
  info.standardRecordLength = lasStandardRecordLength(info.pointFormat);
  if (info.recordLength < info.standardRecordLength) {
    r.error = fail(ReadErrorCode::InvalidHeader, "point data record length", 105);
    return r;
  }
  for (double s : {info.scale.x, info.scale.y, info.scale.z}) {
    if (!std::isfinite(s) || s == 0.0) {
      r.error = fail(ReadErrorCode::InvalidHeader, "scale", 131);
      return r;
    }
  }
  if (!isFinite(info.offset)) {
    r.error = fail(ReadErrorCode::InvalidHeader, "offset", 155);
    return r;
  }

  uint64_t count = legacyCount;
  if (info.versionMinor >= 4) {
    r.evlrStart = load<uint64_t>(d + 235);
    info.evlrCount = load<uint32_t>(d + 243);
    count = load<uint64_t>(d + 247);
    if (legacyCount != 0 && legacyCount != count) {
      r.error = fail(ReadErrorCode::PointCountMismatch, "number of point records", 107);
      return r;
    }
    if (info.evlrCount == 0) r.evlrStart = 0;
  }
  if (count > kMaxCloudPoints) {
    r.error = fail(ReadErrorCode::TooLarge, "points", 247);
    return r;
  }
  if (info.offsetToPointData < info.headerSize) {
    r.error = fail(ReadErrorCode::InvalidHeader, "offset to point data", 96);
    return r;
  }
  if (info.offsetToPointData > fileSize) {
    r.error = fail(ReadErrorCode::Truncated, {}, fileSize);
    return r;
  }
  // VLRs, between the header block and the point data.
  const uint64_t vlrEnd = info.offsetToPointData;
  const uint64_t readLimit = std::min<uint64_t>(vlrEnd, uint64_t{info.headerSize} + kMaxLasVlrAreaBytes);
  if (readLimit > length) {
    r.needBytes = readLimit;
    return r;
  }
  std::vector<uint8_t> extraBytesVlr;
  uint64_t pos = info.headerSize;
  for (uint32_t i = 0; i < info.vlrCount; ++i) {
    if (pos + kVlrHeaderBytes > vlrEnd) {
      warn(h, HeaderWarningCode::VlrOverflow, {});
      break;
    }
    if (pos + kVlrHeaderBytes > readLimit) {
      warn(h, HeaderWarningCode::VlrSkipped, "VLR area");
      break;
    }
    const uint8_t* v = d + pos;
    const std::string userId = fixedString(v + 2, 16);
    const uint16_t recordId = load<uint16_t>(v + 18);
    const uint64_t payload = pos + kVlrHeaderBytes;
    const uint64_t end = payload + load<uint16_t>(v + 20);
    if (end > vlrEnd) {
      warn(h, HeaderWarningCode::VlrOverflow, userId);
      break;
    }
    if (end > readLimit) {
      warn(h, HeaderWarningCode::VlrSkipped, userId);
      break;
    }
    const auto bytes = static_cast<size_t>(end - payload);
    if (userId == "LASF_Projection") {
      keepRecord(r.crs, recordId, d + payload, bytes);
    } else if (userId == "LASF_Spec" && recordId == 4) {
      extraBytesVlr.assign(d + payload, d + end);
    } else if (userId == "laszip encoded" && recordId == 22204) {
      info.compressed = true;
    }
    pos = end;
  }

  // The point data must be there (not for LAZ, whose data is compressed).
  if (!info.compressed) {
    const uint64_t dataEnd = info.offsetToPointData + count * info.recordLength;  // < 2^32 * 2^16 + 2^32
    if (dataEnd > fileSize || (r.evlrStart != 0 && r.evlrStart < dataEnd)) {
      r.error = fail(ReadErrorCode::Truncated, {}, r.evlrStart != 0 ? std::min(fileSize, r.evlrStart) : fileSize);
      return r;
    }
  }

  if (info.pointFormat > highestPointFormat(info.versionMinor)) {
    warn(h, HeaderWarningCode::PointFormatVersion,
         "1." + std::to_string(info.versionMinor) + "/" + std::to_string(info.pointFormat));
  }
  addStandardFields(info.pointFormat, info.fields);
  const auto extra = static_cast<uint32_t>(info.recordLength - info.standardRecordLength);
  info.extraBytesFirstField = static_cast<uint32_t>(info.fields.size());
  if (extra > 0) {
    if (!describeExtraBytes(extraBytesVlr, extra, info.fields)) {
      if (!extraBytesVlr.empty()) warn(h, HeaderWarningCode::ExtraBytesMismatch, {});
      info.fields.push_back(FieldDescription{"extra bytes", 'U', 1, extra, 0});
    }
  }
  buildLayout(h, info, count);
  h.las = std::make_shared<const LasInfo>(std::move(info));
  return r;
}

void applyLasCrs(CloudHeader& header, const LasCrsRecords& records) {
  CoordinateSystem fromWkt, fromKeys;
  bool wktOk = false, keysOk = false;
  if (records.hasWkt) {
    wktOk = parseWkt(records.wkt, fromWkt);
    if (!wktOk) warn(header, HeaderWarningCode::CrsInvalid, "WKT");
  }
  if (records.hasGeoKeys) {
    keysOk = parseGeoTiffKeys(records.geoKeys.data(), records.geoKeys.size(), records.geoDoubles.data(),
                              records.geoDoubles.size(), records.geoAscii, fromKeys);
    if (!keysOk) warn(header, HeaderWarningCode::CrsInvalid, "GeoTIFF");
  }
  const bool wktFlag = header.las != nullptr && header.las->versionMinor >= 4 &&
                       (header.las->globalEncoding & kGlobalEncodingWkt) != 0;
  if (wktOk && (wktFlag || !keysOk)) {
    header.crs = std::move(fromWkt);
  } else if (keysOk) {
    header.crs = std::move(fromKeys);
  }
}

ReadError readLasHeader(const std::filesystem::path& path, CloudHeader& out) {
  ReadError error;
  const FileRevision revision = statRevision(path, error);
  if (!error.ok()) return error;
  out = CloudHeader{};
  out.format = CloudFormat::Las;
  out.layout.revision = revision;
  ReadOnlyFile file;
  if (ReadError e = file.open(path); !e.ok()) return e;

  uint64_t want = std::min(revision.size, kFirstRead);
  std::vector<uint8_t> buffer;
  LasParseResult r;
  for (int attempt = 0; attempt < 3; ++attempt) {
    buffer.resize(static_cast<size_t>(want));
    const size_t got = file.readAt(0, buffer.data(), buffer.size(), error);
    if (!error.ok()) return error;
    if (got < want) return ReadError::make(ReadErrorCode::Stale);  // shrank since stat()
    r = parseLasHeader(buffer.data(), got, revision.size);
    if (r.needBytes == 0) break;
    if (r.needBytes <= want) return ReadError::make(ReadErrorCode::Internal, "header");
    want = std::min(revision.size, r.needBytes);
  }
  if (r.needBytes != 0) return ReadError::make(ReadErrorCode::Internal, "header");
  if (!r.error.ok()) return r.error;
  CloudHeader h = std::move(r.header);
  h.layout.revision = revision;

  // 1.4 EVLRs at the end of the file: only their headers, and the coordinate
  // system records (SPEC 8.1); waveform data may follow and be huge.
  if (r.evlrStart != 0 && h.las != nullptr) {
    uint32_t n = h.las->evlrCount;
    if (n > kMaxLasEvlrs) {
      warn(h, HeaderWarningCode::EvlrSkipped, "EVLR count");
      n = kMaxLasEvlrs;
    }
    uint64_t pos = r.evlrStart;
    std::vector<uint8_t> payload;
    for (uint32_t i = 0; i < n; ++i) {
      if (pos > revision.size || revision.size - pos < kEvlrHeaderBytes) {
        warn(h, HeaderWarningCode::EvlrSkipped, "EVLR");
        break;
      }
      uint8_t e[kEvlrHeaderBytes];
      const size_t got = file.readAt(pos, e, sizeof(e), error);
      if (!error.ok()) return error;
      if (got < sizeof(e)) return ReadError::make(ReadErrorCode::Stale);
      const std::string userId = fixedString(e + 2, 16);
      const uint16_t recordId = load<uint16_t>(e + 18);
      const uint64_t bytes = load<uint64_t>(e + 20);
      const uint64_t start = pos + kEvlrHeaderBytes;
      if (bytes > revision.size - start) {
        warn(h, HeaderWarningCode::EvlrSkipped, userId);
        break;
      }
      if (userId == "LASF_Projection" && isCrsRecord(recordId)) {
        if (bytes > kMaxLasEvlrBytes) {
          warn(h, HeaderWarningCode::EvlrSkipped, userId);
        } else {
          payload.resize(static_cast<size_t>(bytes));
          const size_t read = file.readAt(start, payload.data(), payload.size(), error);
          if (!error.ok()) return error;
          if (read < payload.size()) return ReadError::make(ReadErrorCode::Stale);
          keepRecord(r.crs, recordId, payload.data(), payload.size());
        }
      }
      pos = start + bytes;
    }
  }
  applyLasCrs(h, r.crs);
  out = std::move(h);
  return {};
}

}  // namespace pointloom::io
