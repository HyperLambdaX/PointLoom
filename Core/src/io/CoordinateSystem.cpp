#include "io/CoordinateSystem.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "fast_float/fast_float.h"

namespace pointloom::io {
namespace {

constexpr double kFootMetres = 0.3048;
constexpr double kUsSurveyFootMetres = 1200.0 / 3937.0;
constexpr double kRadiansPerDegree = 3.14159265358979323846 / 180.0;
constexpr double kEquatorialRadius = 6378137.0;
constexpr int kMaxWktDepth = 64;

bool nearlyEqual(double a, double b) noexcept { return std::fabs(a - b) <= 1e-9 * std::max(1.0, std::fabs(b)); }

bool isAlpha(char c) noexcept { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }
char upper(char c) noexcept { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (upper(a[i]) != upper(b[i])) return false;
  }
  return true;
}

// ---- WKT ------------------------------------------------------------------------------
// A WKT string is a tree: KEYWORD[arg, arg, ...] (WKT 1 also allows parentheses),
// where an argument is a quoted text ("" escapes a quote), a number, a bare
// identifier (WKT 2 enumerations, WKT 1 axis directions) or another node.

struct WktNode;

struct WktValue {
  enum class Kind : uint8_t { Text, Number, Bare, Node };
  Kind kind = Kind::Text;
  std::string text;  // Text, Bare, and the token of a Number
  double number = 0.0;
  std::unique_ptr<WktNode> node;
};

struct WktNode {
  std::string keyword;  // upper case
  std::vector<WktValue> args;

  const WktNode* child(std::string_view name) const noexcept {
    for (const WktValue& v : args) {
      if (v.kind == WktValue::Kind::Node && v.node->keyword == name) return v.node.get();
    }
    return nullptr;
  }
  std::string firstText() const {
    for (const WktValue& v : args) {
      if (v.kind == WktValue::Kind::Text) return v.text;
      if (v.kind == WktValue::Kind::Node) break;
    }
    return {};
  }
};

class WktParser {
 public:
  explicit WktParser(std::string_view s) : s_(s) {}

  std::unique_ptr<WktNode> parse() {
    skipSpace();
    return parseNode(0);
  }

 private:
  void skipSpace() noexcept {
    while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) ++pos_;
  }

  std::string_view identifier() noexcept {
    const size_t start = pos_;
    while (pos_ < s_.size() && (isAlpha(s_[pos_]) || isDigit(s_[pos_]) || s_[pos_] == '_')) ++pos_;
    return s_.substr(start, pos_ - start);
  }

  std::unique_ptr<WktNode> parseNode(int depth) {
    if (depth > kMaxWktDepth || pos_ >= s_.size() || !isAlpha(s_[pos_])) return nullptr;
    auto node = std::make_unique<WktNode>();
    for (char c : identifier()) node->keyword.push_back(upper(c));
    skipSpace();
    if (pos_ >= s_.size() || (s_[pos_] != '[' && s_[pos_] != '(')) return nullptr;
    const char close = s_[pos_] == '[' ? ']' : ')';
    ++pos_;
    skipSpace();
    if (pos_ < s_.size() && s_[pos_] == close) {
      ++pos_;
      return node;
    }
    for (;;) {
      skipSpace();
      WktValue value;
      if (!parseValue(value, depth)) return nullptr;
      node->args.push_back(std::move(value));
      skipSpace();
      if (pos_ >= s_.size()) return nullptr;
      if (s_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (s_[pos_] == close) {
        ++pos_;
        return node;
      }
      return nullptr;
    }
  }

  bool parseValue(WktValue& v, int depth) {
    if (pos_ >= s_.size()) return false;
    const char c = s_[pos_];
    if (c == '"') {
      ++pos_;
      v.kind = WktValue::Kind::Text;
      for (;;) {
        if (pos_ >= s_.size()) return false;
        if (s_[pos_] == '"') {
          if (pos_ + 1 < s_.size() && s_[pos_ + 1] == '"') {
            v.text.push_back('"');
            pos_ += 2;
            continue;
          }
          ++pos_;
          return true;
        }
        v.text.push_back(s_[pos_++]);
      }
    }
    if (c == '-' || c == '+' || c == '.' || isDigit(c)) {
      const size_t start = pos_;
      while (pos_ < s_.size() && (isDigit(s_[pos_]) || s_[pos_] == '-' || s_[pos_] == '+' || s_[pos_] == '.' ||
                                  s_[pos_] == 'e' || s_[pos_] == 'E')) {
        ++pos_;
      }
      v.kind = WktValue::Kind::Number;
      v.text = std::string(s_.substr(start, pos_ - start));
      const char* first = v.text.data();
      if (*first == '+') ++first;
      const auto r = fast_float::from_chars(first, v.text.data() + v.text.size(), v.number);
      return r.ec == std::errc() && r.ptr == v.text.data() + v.text.size();
    }
    if (isAlpha(c) || c == '_') {
      const size_t start = pos_;
      const std::string_view word = identifier();
      skipSpace();
      if (pos_ < s_.size() && (s_[pos_] == '[' || s_[pos_] == '(')) {
        pos_ = start;
        v.kind = WktValue::Kind::Node;
        v.node = parseNode(depth + 1);
        return v.node != nullptr;
      }
      v.kind = WktValue::Kind::Bare;
      v.text = std::string(word);
      return true;
    }
    return false;
  }

  std::string_view s_;
  size_t pos_ = 0;
};

bool isProjected(std::string_view k) noexcept { return k == "PROJCS" || k == "PROJCRS" || k == "PROJECTEDCRS"; }
bool isGeographicKeyword(std::string_view k) noexcept { return k == "GEOGCS" || k == "GEOGCRS" || k == "GEOGRAPHICCRS"; }
bool isGeodetic(std::string_view k) noexcept { return k == "GEODCRS" || k == "GEODETICCRS" || k == "GEOCCS"; }
bool isVertical(std::string_view k) noexcept {
  return k == "VERT_CS" || k == "VERTCS" || k == "VERTCRS" || k == "VERTICALCRS";
}
bool isCompound(std::string_view k) noexcept { return k == "COMPD_CS" || k == "COMPOUNDCRS"; }
bool isEngineering(std::string_view k) noexcept {
  return k == "LOCAL_CS" || k == "ENGCRS" || k == "ENGINEERINGCRS";
}

/// BOUNDCRS[SOURCECRS[crs], TARGETCRS[...], ...]: the source CRS.
const WktNode* unwrapBound(const WktNode* n) noexcept {
  if (n == nullptr || n->keyword != "BOUNDCRS") return n;
  const WktNode* source = n->child("SOURCECRS");
  if (source == nullptr) return nullptr;
  for (const WktValue& v : source->args) {
    if (v.kind == WktValue::Kind::Node) return v.node.get();
  }
  return nullptr;
}

uint32_t epsgOf(const WktNode& n) noexcept {
  for (const WktValue& v : n.args) {
    if (v.kind != WktValue::Kind::Node) continue;
    const WktNode& id = *v.node;
    if ((id.keyword != "AUTHORITY" && id.keyword != "ID") || id.args.size() < 2) continue;
    if (id.args[0].kind != WktValue::Kind::Text || !equalsIgnoreCase(id.args[0].text, "EPSG")) continue;
    const WktValue& code = id.args[1];
    uint32_t value = 0;
    const char* end = code.text.data() + code.text.size();
    const auto r = std::from_chars(code.text.data(), end, value);
    if (r.ec == std::errc() && r.ptr == end && value > 0) return value;
  }
  return 0;
}

bool isUnitKeyword(std::string_view k) noexcept { return k == "UNIT" || k == "LENGTHUNIT" || k == "ANGLEUNIT"; }

AxisUnit unitOf(const WktNode& unit, bool angularDefault) {
  if (unit.args.size() < 2 || unit.args[0].kind != WktValue::Kind::Text ||
      unit.args[1].kind != WktValue::Kind::Number) {
    return {};
  }
  const bool angular = unit.keyword == "ANGLEUNIT" || (unit.keyword == "UNIT" && angularDefault);
  return angular ? angularUnit(unit.args[1].number, unit.args[0].text)
                 : linearUnit(unit.args[1].number, unit.args[0].text);
}

AxisUnit directUnit(const WktNode& node, bool angularDefault) {
  for (const WktValue& v : node.args) {
    if (v.kind == WktValue::Kind::Node && isUnitKeyword(v.node->keyword)) return unitOf(*v.node, angularDefault);
  }
  return {};
}

bool verticalAxis(const WktNode& axis) {
  if (axis.args.size() < 2 || axis.args[1].kind != WktValue::Kind::Bare) return false;
  const auto& direction = axis.args[1].text;
  return equalsIgnoreCase(direction, "up") || equalsIgnoreCase(direction, "down");
}

/// A CRS can declare a shared unit or give each WKT2 axis its own unit.
AxisUnit crsUnit(const WktNode& crs, bool angularDefault) {
  AxisUnit unit = directUnit(crs, angularDefault);
  if (unit.specified()) return unit;
  for (const WktValue& v : crs.args) {
    if (v.kind != WktValue::Kind::Node || v.node->keyword != "AXIS") continue;
    if (!isVertical(crs.keyword) && verticalAxis(*v.node)) continue;
    unit = directUnit(*v.node, angularDefault);
    if (unit.specified()) return unit;
  }
  return {};
}

bool hasEllipsoidalCs(const WktNode& crs) noexcept {
  const WktNode* cs = crs.child("CS");
  return cs != nullptr && !cs->args.empty() && cs->args[0].kind == WktValue::Kind::Bare &&
         equalsIgnoreCase(cs->args[0].text, "ellipsoidal");
}

void fillHorizontal(const WktNode& crs, CoordinateSystem& out, bool takeName) {
  if (takeName) out.name = crs.firstText();
  out.epsg = epsgOf(crs);
  out.geographic = isGeographicKeyword(crs.keyword) || (isGeodetic(crs.keyword) && hasEllipsoidalCs(crs));
  out.horizontal = crsUnit(crs, out.geographic);
  if (out.vertical.specified()) return;
  for (const WktValue& v : crs.args) {
    if (v.kind == WktValue::Kind::Node && v.node->keyword == "AXIS" && verticalAxis(*v.node)) {
      out.vertical = directUnit(*v.node, false);
      break;
    }
  }
}

void fillVertical(const WktNode& crs, CoordinateSystem& out) {
  out.verticalName = crs.firstText();
  out.verticalEpsg = epsgOf(crs);
  out.vertical = crsUnit(crs, false);
}

// ---- GeoTIFF --------------------------------------------------------------------------

constexpr uint16_t kGeoDoubleParamsTag = 34736;
constexpr uint16_t kGeoAsciiParamsTag = 34737;
constexpr uint16_t kUserDefined = 32767;

enum GeoKey : uint16_t {
  GTModelType = 1024,
  GTCitation = 1026,
  GeographicType = 2048,
  GeogCitation = 2049,
  GeogAngularUnits = 2054,
  ProjectedCSType = 3072,
  PCSCitation = 3073,
  ProjLinearUnits = 3076,
  ProjLinearUnitSize = 3077,
  VerticalCSType = 4096,
  VerticalCitation = 4097,
  VerticalUnits = 4099,
};

uint16_t loadU16(const uint8_t* p) noexcept {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return v;
}

std::string cleanCitation(std::string_view s) {
  // GeoAsciiParams entries end with '|'; some writers leave NULs or spaces.
  while (!s.empty() && (s.back() == '|' || s.back() == '\0' || s.back() == ' ')) s.remove_suffix(1);
  while (!s.empty() && (s.front() == ' ' || s.front() == '\0')) s.remove_prefix(1);
  return std::string(s);
}

}  // namespace

AxisUnit linearUnit(double metresPerUnit, std::string name) {
  AxisUnit u;
  if (!(std::isfinite(metresPerUnit) && metresPerUnit > 0.0)) return u;
  u.name = std::move(name);
  u.metresPerUnit = metresPerUnit;
  if (nearlyEqual(metresPerUnit, 1.0)) {
    u.kind = UnitKind::Metre;
    u.metresPerUnit = 1.0;
  } else if (nearlyEqual(metresPerUnit, kFootMetres)) {
    u.kind = UnitKind::Foot;
    u.metresPerUnit = kFootMetres;
  } else if (nearlyEqual(metresPerUnit, kUsSurveyFootMetres)) {
    u.kind = UnitKind::UsSurveyFoot;
    u.metresPerUnit = kUsSurveyFootMetres;
  } else {
    u.kind = UnitKind::Other;
  }
  return u;
}

AxisUnit angularUnit(double radiansPerUnit, std::string name) {
  AxisUnit u;
  if (!(std::isfinite(radiansPerUnit) && radiansPerUnit > 0.0)) return u;
  u.name = std::move(name);
  if (nearlyEqual(radiansPerUnit, kRadiansPerDegree)) {
    u.kind = UnitKind::Degree;
    u.metresPerUnit = kMetresPerDegree;
  } else {
    u.kind = UnitKind::Other;
    u.metresPerUnit = radiansPerUnit * kEquatorialRadius;
  }
  return u;
}

AxisUnit unitFromEpsgCode(uint32_t code) {
  switch (code) {
    case 9001: return linearUnit(1.0, "metre");
    case 9002: return linearUnit(kFootMetres, "foot");
    case 9003: return linearUnit(kUsSurveyFootMetres, "US survey foot");
    case 9030: return linearUnit(1852.0, "nautical mile");
    case 9036: return linearUnit(1000.0, "kilometre");
    case 9101: return angularUnit(1.0, "radian");
    case 9102:
    case 9122: return angularUnit(kRadiansPerDegree, "degree");
    case 9105: return angularUnit(3.14159265358979323846 / 200.0, "grad");
    default: return {};
  }
}

bool parseWkt(std::string_view wkt, CoordinateSystem& out) {
  while (!wkt.empty() && (wkt.back() == '\0' || wkt.back() == ' ' || wkt.back() == '\n' || wkt.back() == '\r')) {
    wkt.remove_suffix(1);
  }
  std::unique_ptr<WktNode> root;
  try {
    root = WktParser(wkt).parse();
  } catch (const std::bad_alloc&) {
    return false;
  }
  const WktNode* n = unwrapBound(root.get());
  if (n == nullptr) return false;

  CoordinateSystem crs;
  crs.source = CrsSource::Wkt;
  crs.wkt = std::string(wkt);
  if (isCompound(n->keyword)) {
    crs.name = n->firstText();
    bool horizontalDone = false;
    for (const WktValue& v : n->args) {
      if (v.kind != WktValue::Kind::Node) continue;
      const WktNode* part = unwrapBound(v.node.get());
      if (part == nullptr) continue;
      if (isVertical(part->keyword)) {
        fillVertical(*part, crs);
      } else if (!horizontalDone && (isProjected(part->keyword) || isGeographicKeyword(part->keyword) ||
                                     isGeodetic(part->keyword) || isEngineering(part->keyword))) {
        fillHorizontal(*part, crs, false);
        horizontalDone = true;
      }
    }
    if (crs.epsg == 0) crs.epsg = epsgOf(*n);
  } else if (isVertical(n->keyword)) {
    crs.name = n->firstText();
    fillVertical(*n, crs);
  } else if (isProjected(n->keyword) || isGeographicKeyword(n->keyword) || isGeodetic(n->keyword) ||
             isEngineering(n->keyword)) {
    fillHorizontal(*n, crs, true);
  } else {
    return false;  // not a coordinate reference system (a math transform, for example)
  }
  completeUnits(crs);
  out = std::move(crs);
  return true;
}

bool parseGeoTiffKeys(const uint8_t* directory, size_t directoryBytes, const uint8_t* doubles, size_t doubleBytes,
                      std::string_view ascii, CoordinateSystem& out) {
  if (directory == nullptr || directoryBytes < 8) return false;
  const size_t shorts = directoryBytes / 2;
  const uint16_t keyCount = loadU16(directory + 6);
  if (loadU16(directory) != 1 || 4 + size_t{keyCount} * 4 > shorts) return false;

  uint16_t model = 0, geographicType = 0, projectedType = 0, verticalType = 0;
  uint16_t linearUnits = 0, angularUnits = 0, verticalUnits = 0;
  double linearUnitSize = 0.0;
  std::string gtCitation, geogCitation, pcsCitation, verticalCitation;
  const size_t doubleCount = doubles != nullptr ? doubleBytes / 8 : 0;

  for (size_t k = 0; k < keyCount; ++k) {
    const uint8_t* entry = directory + 8 + k * 8;
    const uint16_t id = loadU16(entry);
    const uint16_t location = loadU16(entry + 2);
    const uint16_t count = loadU16(entry + 4);
    const uint16_t value = loadU16(entry + 6);
    if (location == 0) {
      switch (id) {
        case GTModelType: model = value; break;
        case GeographicType: geographicType = value; break;
        case GeogAngularUnits: angularUnits = value; break;
        case ProjectedCSType: projectedType = value; break;
        case ProjLinearUnits: linearUnits = value; break;
        case VerticalCSType: verticalType = value; break;
        case VerticalUnits: verticalUnits = value; break;
        default: break;
      }
    } else if (location == kGeoDoubleParamsTag) {
      if (id == ProjLinearUnitSize && count >= 1 && size_t{value} < doubleCount) {
        std::memcpy(&linearUnitSize, doubles + size_t{value} * 8, 8);
      }
    } else if (location == kGeoAsciiParamsTag) {
      if (size_t{value} > ascii.size() || size_t{count} > ascii.size() - value) continue;
      std::string text = cleanCitation(ascii.substr(value, count));
      switch (id) {
        case GTCitation: gtCitation = std::move(text); break;
        case GeogCitation: geogCitation = std::move(text); break;
        case PCSCitation: pcsCitation = std::move(text); break;
        case VerticalCitation: verticalCitation = std::move(text); break;
        default: break;
      }
    }
  }

  CoordinateSystem crs;
  crs.source = CrsSource::GeoTiff;
  const bool projected = model == 1 || (model == 0 && projectedType != 0);
  crs.geographic = model == 2 || (!projected && model != 3 && geographicType != 0);
  if (projected) {
    if (projectedType != 0 && projectedType != kUserDefined) crs.epsg = projectedType;
    if (linearUnits == kUserDefined) {
      crs.horizontal = linearUnit(linearUnitSize, "user-defined");
    } else if (linearUnits != 0) {
      crs.horizontal = unitFromEpsgCode(linearUnits);
    }
    crs.name = !pcsCitation.empty() ? pcsCitation : gtCitation;
  } else if (crs.geographic) {
    if (geographicType != 0 && geographicType != kUserDefined) crs.epsg = geographicType;
    crs.horizontal = angularUnits != 0 ? unitFromEpsgCode(angularUnits) : angularUnit(kRadiansPerDegree, "degree");
    crs.name = !geogCitation.empty() ? geogCitation : gtCitation;
  } else {
    crs.name = gtCitation;
    if (linearUnits != 0) crs.horizontal = unitFromEpsgCode(linearUnits);
  }
  if (verticalType != 0 && verticalType != kUserDefined) crs.verticalEpsg = verticalType;
  crs.verticalName = verticalCitation;
  if (verticalUnits != 0) crs.vertical = unitFromEpsgCode(verticalUnits);
  completeUnits(crs);
  out = std::move(crs);
  return true;
}

void completeUnits(CoordinateSystem& crs) {
  if (crs.geographic && !crs.horizontal.specified()) crs.horizontal = angularUnit(kRadiansPerDegree, "degree");
  if (crs.vertical.specified()) return;
  if (crs.geographic || crs.horizontal.kind == UnitKind::Degree) {
    crs.vertical = linearUnit(1.0, "metre");
  } else if (crs.horizontal.specified()) {
    crs.vertical = crs.horizontal;
  }
}

}  // namespace pointloom::io
