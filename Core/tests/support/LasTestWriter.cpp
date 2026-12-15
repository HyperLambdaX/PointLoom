#include "support/LasTestWriter.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#include "support/PcdTestWriter.hpp"

namespace pointloom::test {
namespace {

template <typename T>
void put(std::string& s, T v) {
  char b[sizeof(T)];
  std::memcpy(b, &v, sizeof(T));
  s.append(b, sizeof(T));
}

template <typename T>
void putAt(std::string& s, size_t offset, T v) {
  std::memcpy(&s[offset], &v, sizeof(T));
}

void putFixed(std::string& s, const std::string& text, size_t n) {
  std::string t = text.substr(0, n);
  t.resize(n, '\0');
  s += t;
}

bool hasRgb(uint8_t pf) noexcept { return pf == 2 || pf == 3 || pf == 5 || pf == 7 || pf == 8 || pf == 10; }
bool hasGps(uint8_t pf) noexcept { return pf == 1 || pf >= 3; }
bool hasWave(uint8_t pf) noexcept { return pf == 4 || pf == 5 || pf == 9 || pf == 10; }

void putPoint(std::string& s, const LasSpec& spec, const LasPoint& p, uint64_t record) {
  const uint8_t pf = spec.pointFormat;
  put<int32_t>(s, p.x);
  put<int32_t>(s, p.y);
  put<int32_t>(s, p.z);
  put<uint16_t>(s, p.intensity);
  if (pf < 6) {
    put<uint8_t>(s, static_cast<uint8_t>((p.returnNumber & 7) | ((p.returnCount & 7) << 3)));
    put<uint8_t>(s, static_cast<uint8_t>((p.classification & 0x1F) | (p.synthetic ? 0x20 : 0) | (p.keyPoint ? 0x40 : 0) |
                                         (p.withheld ? 0x80 : 0)));
    put<int8_t>(s, static_cast<int8_t>(p.scanAngle));
    put<uint8_t>(s, p.userData);
    put<uint16_t>(s, p.pointSourceId);
    if (hasGps(pf)) put<double>(s, p.gpsTime);
  } else {
    put<uint8_t>(s, static_cast<uint8_t>((p.returnNumber & 15) | ((p.returnCount & 15) << 4)));
    put<uint8_t>(s, static_cast<uint8_t>((p.synthetic ? 1 : 0) | (p.keyPoint ? 2 : 0) | (p.withheld ? 4 : 0) |
                                         (p.overlap ? 8 : 0)));
    put<uint8_t>(s, p.classification);
    put<uint8_t>(s, p.userData);
    put<int16_t>(s, p.scanAngle);
    put<uint16_t>(s, p.pointSourceId);
    put<double>(s, p.gpsTime);
  }
  if (hasRgb(pf)) {
    put<uint16_t>(s, p.red);
    put<uint16_t>(s, p.green);
    put<uint16_t>(s, p.blue);
  }
  if (pf == 8 || pf == 10) put<uint16_t>(s, p.nir);
  if (hasWave(pf)) s.append(29, '\0');
  for (uint16_t e = 0; e < spec.extraBytes; ++e) put<uint8_t>(s, static_cast<uint8_t>(record * 7 + e));
}

void putVlr(std::string& s, const LasRecord& r, bool extended) {
  put<uint16_t>(s, 0);
  putFixed(s, r.userId, 16);
  put<uint16_t>(s, r.recordId);
  if (extended) put<uint64_t>(s, r.payload.size());
  else put<uint16_t>(s, static_cast<uint16_t>(r.payload.size()));
  putFixed(s, r.description, 32);
  s += r.payload;
}

}  // namespace

uint16_t LasSpec::standardRecordLength() const noexcept {
  static constexpr uint16_t kLengths[] = {20, 28, 26, 34, 57, 63, 30, 36, 38, 59, 67};
  return pointFormat <= 10 ? kLengths[pointFormat] : 20;
}

std::string buildLas(const LasSpec& spec, const LasPointFn& point) {
  const uint8_t minor = spec.versionMinor;
  const uint16_t baseHeader = minor <= 2 ? 227 : minor == 3 ? 235 : 375;
  const auto headerSize = static_cast<uint16_t>(spec.headerSizeOverride >= 0 ? spec.headerSizeOverride
                                                                             : baseHeader + spec.headerPadding);
  std::string vlrBytes;
  for (const LasRecord& r : spec.vlrs) putVlr(vlrBytes, r, false);
  const uint64_t naturalOffset = std::max<uint64_t>(headerSize, baseHeader) + vlrBytes.size();
  const auto offset =
      static_cast<uint32_t>(spec.offsetToPointDataOverride >= 0 ? spec.offsetToPointDataOverride : naturalOffset);
  const auto recordLength =
      static_cast<uint16_t>(spec.recordLengthOverride >= 0 ? spec.recordLengthOverride : spec.recordLength());
  const uint64_t count = spec.countOverride >= 0 ? static_cast<uint64_t>(spec.countOverride) : spec.pointCount;

  std::string points;
  double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
  const double scale[3] = {spec.scale.x, spec.scale.y, spec.scale.z};
  const double off[3] = {spec.offset.x, spec.offset.y, spec.offset.z};
  for (uint64_t i = 0; i < spec.pointCount; ++i) {
    const LasPoint p = point(i);
    putPoint(points, spec, p, i);
    const int32_t raw[3] = {p.x, p.y, p.z};
    for (int a = 0; a < 3; ++a) {
      const double w = raw[a] * scale[a] + off[a];
      if (i == 0 || w < lo[a]) lo[a] = w;
      if (i == 0 || w > hi[a]) hi[a] = w;
    }
  }

  std::string s;
  putFixed(s, "LASF", 4);
  put<uint16_t>(s, 0);  // file source id
  put<uint16_t>(s, spec.globalEncoding);
  s.append(16, '\0');  // project GUID
  put<uint8_t>(s, 1);
  put<uint8_t>(s, minor);
  putFixed(s, spec.systemIdentifier, 32);
  putFixed(s, spec.generatingSoftware, 32);
  put<uint16_t>(s, 100);   // creation day
  put<uint16_t>(s, 2026);  // creation year
  put<uint16_t>(s, headerSize);
  put<uint32_t>(s, offset);
  put<uint32_t>(s, static_cast<uint32_t>(spec.vlrs.size()));
  put<uint8_t>(s, static_cast<uint8_t>(spec.pointFormat | spec.formatFlags));
  put<uint16_t>(s, recordLength);
  const bool legacyZero = minor >= 4 && (spec.legacyCountZero || spec.pointFormat >= 6 ||
                                         count > std::numeric_limits<uint32_t>::max());
  const uint32_t legacy = spec.legacyCountOverride >= 0 ? static_cast<uint32_t>(spec.legacyCountOverride)
                          : legacyZero                  ? 0
                                                        : static_cast<uint32_t>(count);
  put<uint32_t>(s, legacy);
  put<uint32_t>(s, legacy);  // points by return: all first returns
  for (int k = 1; k < 5; ++k) put<uint32_t>(s, 0);
  for (double v : scale) put<double>(s, v);
  for (double v : off) put<double>(s, v);
  for (int a = 0; a < 3; ++a) {
    put<double>(s, hi[a]);
    put<double>(s, lo[a]);
  }
  if (minor >= 3) put<uint64_t>(s, 0);  // start of waveform data
  if (minor >= 4) {
    put<uint64_t>(s, 0);  // start of first EVLR, patched below
    put<uint32_t>(s, static_cast<uint32_t>(spec.evlrs.size()));
    put<uint64_t>(s, count);
    put<uint64_t>(s, count);
    for (int k = 1; k < 15; ++k) put<uint64_t>(s, 0);
  }
  if (s.size() < headerSize) s.append(headerSize - s.size(), '\0');
  s += vlrBytes;
  if (s.size() < offset) s.append(offset - s.size(), '\0');
  s += points;
  if (minor >= 4) {
    const uint64_t evlrStart = spec.evlrStartOverride >= 0 ? static_cast<uint64_t>(spec.evlrStartOverride)
                               : spec.evlrs.empty()        ? 0
                                                           : s.size();
    putAt<uint64_t>(s, 235, evlrStart);
    for (const LasRecord& r : spec.evlrs) putVlr(s, r, true);
  }
  return s;
}

void writeLas(const std::filesystem::path& path, const LasSpec& spec, const LasPointFn& point) {
  writeBytes(path, buildLas(spec, point));
}

std::vector<LasRecord> geoTiffRecords(const std::vector<GeoKeyShort>& shorts, const std::vector<GeoKeyAscii>& ascii,
                                      const std::vector<GeoKeyDouble>& doubles) {
  struct Entry {
    uint16_t id, location, count, value;
  };
  std::vector<Entry> entries;
  for (const GeoKeyShort& k : shorts) entries.push_back({k.id, 0, 1, k.value});
  std::string asciiParams;
  for (const GeoKeyAscii& k : ascii) {
    entries.push_back({k.id, 34737, static_cast<uint16_t>(k.text.size() + 1), static_cast<uint16_t>(asciiParams.size())});
    asciiParams += k.text + "|";
  }
  std::string doubleParams;
  for (const GeoKeyDouble& k : doubles) {
    entries.push_back({k.id, 34736, 1, static_cast<uint16_t>(doubleParams.size() / 8)});
    put<double>(doubleParams, k.value);
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.id < b.id; });
  std::string directory;
  for (uint16_t v : {uint16_t{1}, uint16_t{1}, uint16_t{0}, static_cast<uint16_t>(entries.size())}) put<uint16_t>(directory, v);
  for (const Entry& e : entries) {
    put<uint16_t>(directory, e.id);
    put<uint16_t>(directory, e.location);
    put<uint16_t>(directory, e.count);
    put<uint16_t>(directory, e.value);
  }
  std::vector<LasRecord> records{{"LASF_Projection", 34735, directory, "GeoKeyDirectoryTag"}};
  if (!doubleParams.empty()) records.push_back({"LASF_Projection", 34736, doubleParams, "GeoDoubleParamsTag"});
  if (!asciiParams.empty()) records.push_back({"LASF_Projection", 34737, asciiParams + '\0', "GeoAsciiParamsTag"});
  return records;
}

LasRecord wktRecord(const std::string& wkt) { return LasRecord{"LASF_Projection", 2112, wkt + '\0', "OGC WKT"}; }

LasRecord extraBytesRecord(const std::vector<ExtraBytesField>& fields) {
  std::string payload;
  for (const ExtraBytesField& f : fields) {
    put<uint16_t>(payload, 0);
    put<uint8_t>(payload, f.type);
    put<uint8_t>(payload, f.options);
    putFixed(payload, f.name, 32);
    payload.append(4 + 24 * 5, '\0');
    putFixed(payload, "", 32);
  }
  return LasRecord{"LASF_Spec", 4, payload, "Extra Bytes"};
}

}  // namespace pointloom::test
