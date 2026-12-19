// PCD header parsing (SPEC 8.1, PCD format details): keywords, validation, roles,
// warnings and the limits that keep every size computation bounded.

#include <catch_amalgamated.hpp>

#include <string>

#include "io/PcdHeader.hpp"

using namespace pointloom;
using namespace pointloom::io;

namespace {

HeaderParseResult parse(const std::string& text, uint64_t fileSize = 0) {
  return parsePcdHeader(text.data(), text.size(), fileSize == 0 ? text.size() : fileSize);
}

/// A binary header followed by `points * recordBytes` zero bytes.
std::string withBinaryData(const std::string& header, uint64_t bytes) { return header + std::string(bytes, '\0'); }

const std::string kXyzBinary =
    "# .PCD v0.7 - Point Cloud Data file format\n"
    "VERSION 0.7\n"
    "FIELDS x y z\n"
    "SIZE 4 4 4\n"
    "TYPE F F F\n"
    "COUNT 1 1 1\n"
    "WIDTH 2\n"
    "HEIGHT 1\n"
    "VIEWPOINT 1 2 3 1 0 0 0\n"
    "POINTS 2\n"
    "DATA binary\n";

std::string replaceLine(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  REQUIRE(at != std::string::npos);
  text.replace(at, from.size(), to);
  return text;
}

}  // namespace

TEST_CASE("A typical binary header", "[pcd][header]") {
  const std::string file = withBinaryData(kXyzBinary, 24);
  const HeaderParseResult r = parse(file);
  REQUIRE(r.error.ok());
  const PcdHeader& h = r.header;
  CHECK(h.version == "0.7");
  CHECK(h.format == PcdDataFormat::Binary);
  CHECK(h.pointCount == 2);
  CHECK(h.width == 2);
  CHECK(h.height == 1);
  CHECK(h.recordBytes == 12);
  CHECK(h.dataOffset == kXyzBinary.size());
  CHECK(h.headerLines == 11);
  CHECK(h.x == 0);
  CHECK(h.y == 1);
  CHECK(h.z == 2);
  CHECK(h.fields[1].recordOffset == 4);
  CHECK(h.viewpoint[0] == 1.0);  // stored ...
  CHECK(h.viewpoint[3] == 1.0);
  CHECK(h.warnings.empty());
  CHECK_FALSE(h.hasIntensity());
  CHECK_FALSE(h.hasColor());
}

TEST_CASE("Header syntax variants", "[pcd][header]") {
  SECTION("COUNT may be omitted") {
    const std::string text = replaceLine(kXyzBinary, "COUNT 1 1 1\n", "");
    const HeaderParseResult r = parse(withBinaryData(text, 24));
    REQUIRE(r.error.ok());
    CHECK(r.header.fields[2].count == 1);
  }
  SECTION("CRLF line endings, comments, blank lines and tabs") {
    std::string text;
    for (char c : kXyzBinary) {
      if (c == '\n') text += "\r\n";
      else text += c;
    }
    text = replaceLine(text, "FIELDS x y z", "# a comment\r\n\r\nFIELDS\tx  y\t z");
    const HeaderParseResult r = parse(withBinaryData(text, 24));
    REQUIRE(r.error.ok());
    CHECK(r.header.fields.size() == 3);
    CHECK(r.header.dataOffset == text.size());
  }
  SECTION("COLUMNS is an old name for FIELDS") {
    const HeaderParseResult r = parse(withBinaryData(replaceLine(kXyzBinary, "FIELDS", "COLUMNS"), 24));
    REQUIRE(r.error.ok());
  }
  SECTION("old files without WIDTH / HEIGHT use POINTS") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2\n", "");
    text = replaceLine(text, "HEIGHT 1\n", "");
    const HeaderParseResult r = parse(withBinaryData(text, 24));
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 2);
    CHECK(r.header.height == 1);
  }
  SECTION("WIDTH x HEIGHT without POINTS") {
    const HeaderParseResult r = parse(withBinaryData(replaceLine(kXyzBinary, "POINTS 2\n", ""), 24));
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 2);
  }
  SECTION("organized clouds") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2", "WIDTH 3");
    text = replaceLine(text, "HEIGHT 1", "HEIGHT 4");
    text = replaceLine(text, "POINTS 2", "POINTS 12");
    const HeaderParseResult r = parse(withBinaryData(text, 12 * 12));
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 12);
  }
  SECTION("the DATA line may be the last line of an empty cloud") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2", "WIDTH 0");
    text = replaceLine(text, "POINTS 2", "POINTS 0");
    text = replaceLine(text, "DATA binary\n", "DATA ascii");
    const HeaderParseResult r = parse(text);
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 0);
  }
}

TEST_CASE("Unknown keywords are skipped with a warning; unknown DATA is an error", "[pcd][header]") {
  const std::string text = replaceLine(kXyzBinary, "POINTS 2\n", "POINTS 2\nSENSOR lidar-7 front\n");
  const HeaderParseResult r = parse(withBinaryData(text, 24));
  REQUIRE(r.error.ok());
  REQUIRE(r.header.warnings.size() == 1);
  CHECK(r.header.warnings[0].code == HeaderWarningCode::UnknownKeyword);
  CHECK(r.header.warnings[0].token == "SENSOR");
  CHECK(r.header.warnings[0].line == 11);

  for (const char* value : {"DATA binaryx", "DATA BINARY", "DATA lzf", "DATA ascii_compressed"}) {
    CAPTURE(value);
    const HeaderParseResult bad = parse(withBinaryData(replaceLine(kXyzBinary, "DATA binary", value), 24));
    CHECK(bad.error.code == ReadErrorCode::UnsupportedDataFormat);
  }
}

TEST_CASE("Invalid headers are rejected with a structured error", "[pcd][header]") {
  struct Case {
    const char* from;
    const char* to;
    ReadErrorCode code;
  };
  const Case cases[] = {
      {"SIZE 4 4 4", "SIZE 4 4", ReadErrorCode::InvalidHeader},
      {"TYPE F F F", "TYPE F F F F", ReadErrorCode::InvalidHeader},
      {"COUNT 1 1 1", "COUNT 1 1", ReadErrorCode::InvalidHeader},
      {"COUNT 1 1 1", "COUNT 1 0 1", ReadErrorCode::MissingCoordinates},  // y dropped (COUNT 0)
      {"COUNT 1 1 1", "COUNT 1 -1 1", ReadErrorCode::InvalidHeader},
      {"SIZE 4 4 4", "SIZE 4 2 4", ReadErrorCode::UnsupportedFieldType},  // F2
      {"SIZE 4 4 4", "SIZE 4 3 4", ReadErrorCode::UnsupportedFieldType},
      {"TYPE F F F", "TYPE F X F", ReadErrorCode::UnsupportedFieldType},
      {"TYPE F F F", "TYPE F FF F", ReadErrorCode::InvalidHeader},
      {"SIZE 4 4 4", "SIZE 4 four 4", ReadErrorCode::InvalidHeader},
      {"WIDTH 2", "WIDTH two", ReadErrorCode::InvalidHeader},
      {"WIDTH 2", "WIDTH -2", ReadErrorCode::InvalidHeader},
      {"WIDTH 2", "WIDTH 2 3", ReadErrorCode::InvalidHeader},
      {"POINTS 2", "POINTS 3", ReadErrorCode::PointCountMismatch},
      {"VIEWPOINT 1 2 3 1 0 0 0", "VIEWPOINT 1 2 3 1 0 0", ReadErrorCode::InvalidHeader},
      {"VIEWPOINT 1 2 3 1 0 0 0", "VIEWPOINT 1 2 3 1 0 0 q", ReadErrorCode::InvalidHeader},
      {"FIELDS x y z", "FIELDS x y w", ReadErrorCode::MissingCoordinates},
      {"HEIGHT 1\n", "HEIGHT 1\nHEIGHT 1\n", ReadErrorCode::InvalidHeader},  // duplicate keyword
      {"DATA binary", "DATA", ReadErrorCode::InvalidHeader},
      {"FIELDS x y z", "FIELDS x y z?", ReadErrorCode::MissingCoordinates},
      {"VERSION 0.7\n", "VERSION 0.7\n%%%\n", ReadErrorCode::InvalidHeader},  // not a keyword
      {"WIDTH 2", "WIDTH 4294967295", ReadErrorCode::PointCountMismatch},
  };
  for (const Case& c : cases) {
    CAPTURE(c.to);
    const HeaderParseResult r = parse(withBinaryData(replaceLine(kXyzBinary, c.from, c.to), 24));
    CHECK(r.error.code == c.code);
  }

  SECTION("x, y, z need COUNT 1") {
    const HeaderParseResult r = parse(withBinaryData(replaceLine(kXyzBinary, "COUNT 1 1 1", "COUNT 2 1 1"), 32));
    CHECK(r.error.code == ReadErrorCode::MissingCoordinates);
    CHECK(r.error.token == "x");
  }
  SECTION("missing FIELDS / SIZE / TYPE / DATA") {
    CHECK(parse(withBinaryData(replaceLine(kXyzBinary, "FIELDS x y z\n", ""), 24)).error.code ==
          ReadErrorCode::InvalidHeader);
    CHECK(parse(withBinaryData(replaceLine(kXyzBinary, "SIZE 4 4 4\n", ""), 24)).error.code ==
          ReadErrorCode::InvalidHeader);
    CHECK(parse(withBinaryData(replaceLine(kXyzBinary, "TYPE F F F\n", ""), 24)).error.code ==
          ReadErrorCode::InvalidHeader);
    const HeaderParseResult noData = parse(replaceLine(kXyzBinary, "DATA binary\n", ""));
    CHECK(noData.error.code == ReadErrorCode::InvalidHeader);
    CHECK(noData.error.token == "DATA");
  }
  SECTION("no point count at all") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2\n", "");
    text = replaceLine(text, "HEIGHT 1\n", "");
    text = replaceLine(text, "POINTS 2\n", "");
    CHECK(parse(withBinaryData(text, 24)).error.code == ReadErrorCode::InvalidHeader);
  }
  SECTION("HEIGHT without WIDTH") {
    const HeaderParseResult r = parse(withBinaryData(replaceLine(kXyzBinary, "WIDTH 2\n", ""), 24));
    CHECK(r.error.code == ReadErrorCode::InvalidHeader);
    CHECK(r.error.token == "WIDTH");
  }
  SECTION("control bytes mean this is not a PCD header") {
    const std::string binary = std::string("\x89PNG\r\n\x1a\n", 8) + std::string(64, '\0');
    CHECK(parse(binary).error.code == ReadErrorCode::InvalidHeader);
  }
}

TEST_CASE("Sizes that would overflow or exceed the limits", "[pcd][header]") {
  SECTION("WIDTH x HEIGHT overflows") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2", "WIDTH 4294967295");
    text = replaceLine(text, "HEIGHT 1", "HEIGHT 4294967295");
    text = replaceLine(text, "POINTS 2\n", "");
    CHECK(parse(withBinaryData(text, 24)).error.code == ReadErrorCode::TooLarge);
    text = replaceLine(text, "HEIGHT 4294967295", "HEIGHT 18446744073709551615");
    CHECK(parse(withBinaryData(text, 24)).error.code == ReadErrorCode::TooLarge);
  }
  SECTION("more points than the reader supports") {
    std::string text = replaceLine(kXyzBinary, "WIDTH 2", "WIDTH 4294967296");
    text = replaceLine(text, "POINTS 2\n", "");
    CHECK(parse(withBinaryData(text, 24)).error.code == ReadErrorCode::TooLarge);
  }
  SECTION("a huge COUNT") {
    CHECK(parse(withBinaryData(replaceLine(kXyzBinary, "COUNT 1 1 1", "COUNT 1 1 1099511627776"), 24)).error.code !=
          ReadErrorCode::None);
    const std::string text =
        replaceLine(replaceLine(replaceLine(kXyzBinary, "FIELDS x y z", "FIELDS x y z h"), "SIZE 4 4 4", "SIZE 4 4 4 8"),
                    "TYPE F F F", "TYPE F F F F");
    const std::string huge = replaceLine(text, "COUNT 1 1 1", "COUNT 1 1 1 1000000");
    CHECK(parse(withBinaryData(huge, 24)).error.code == ReadErrorCode::TooLarge);
  }
  SECTION("binary data shorter than WIDTH x HEIGHT records") {
    const HeaderParseResult r = parse(withBinaryData(kXyzBinary, 23));
    CHECK(r.error.code == ReadErrorCode::Truncated);
    std::string text = replaceLine(kXyzBinary, "WIDTH 2", "WIDTH 1000000000");
    text = replaceLine(text, "POINTS 2", "POINTS 1000000000");
    CHECK(parse(withBinaryData(text, 24)).error.code == ReadErrorCode::Truncated);
  }
  SECTION("a header without DATA in the first MB") {
    std::string text = "VERSION 0.7\n";
    while (text.size() <= kMaxHeaderBytes) text += "# padding padding padding padding padding padding\n";
    const HeaderParseResult r = parse(text, text.size() + 100);
    CHECK(r.error.code == ReadErrorCode::TooLarge);
  }
  SECTION("a buffer that ends inside the header asks for more") {
    const std::string file = withBinaryData(kXyzBinary, 24);
    const HeaderParseResult r = parsePcdHeader(file.data(), 40, file.size());
    CHECK(r.needMoreData);
  }
}

TEST_CASE("binary_compressed size words are validated before anything is allocated", "[pcd][header]") {
  const std::string header = replaceLine(kXyzBinary, "DATA binary", "DATA binary_compressed");
  auto file = [&](uint32_t compressed, uint32_t uncompressed, size_t payload) {
    std::string f = header;
    f.append(reinterpret_cast<const char*>(&compressed), 4);
    f.append(reinterpret_cast<const char*>(&uncompressed), 4);
    f.append(payload, '\0');
    return f;
  };
  CHECK(parse(file(10, 24, 10)).error.ok());
  CHECK(parse(file(10, 25, 10)).error.code == ReadErrorCode::CorruptData);           // not N x packed bytes
  CHECK(parse(file(11, 24, 10)).error.code == ReadErrorCode::Truncated);             // longer than the file
  CHECK(parse(file(0xFFFFFFFFu, 24, 10)).error.code == ReadErrorCode::Truncated);
  CHECK(parse(file(0, 24, 0)).error.code == ReadErrorCode::CorruptData);             // no payload for 2 points
  CHECK(parse(header + "\x01\x00").error.code == ReadErrorCode::Truncated);           // size words cut off
  const HeaderParseResult partial = parsePcdHeader(header.data(), header.size(), header.size() + 30);
  CHECK(partial.needMoreData);

  SECTION("padding fields take no space in the compressed layout (as in PCL)") {
    std::string padded = replaceLine(header, "FIELDS x y z", "FIELDS x _ y z");
    padded = replaceLine(padded, "SIZE 4 4 4", "SIZE 4 1 4 4");
    padded = replaceLine(padded, "TYPE F F F", "TYPE F U F F");
    padded = replaceLine(padded, "COUNT 1 1 1", "COUNT 1 4 1 1");
    std::string f = padded;
    const uint32_t c = 10, u = 24;
    f.append(reinterpret_cast<const char*>(&c), 4);
    f.append(reinterpret_cast<const char*>(&u), 4);
    f.append(10, '\0');
    const HeaderParseResult r = parse(f);
    REQUIRE(r.error.ok());
    CHECK(r.header.recordBytes == 16);
    CHECK(r.header.packedBytes == 12);
    CHECK(r.header.fields[2].planeOffset == 8);  // x block (2 x 4 bytes), then y
    CHECK(r.header.fields[3].planeOffset == 16);
  }
}

TEST_CASE("Field roles follow the priority lists", "[pcd][header]") {
  auto header = [](const std::string& fields, const std::string& sizes, const std::string& types,
                   const std::string& counts) {
    return "FIELDS " + fields + "\nSIZE " + sizes + "\nTYPE " + types + "\nCOUNT " + counts +
           "\nWIDTH 0\nHEIGHT 1\nPOINTS 0\nDATA ascii\n";
  };
  SECTION("intensity > i > reflectance; rgba > rgb; label > classification > class") {
    const HeaderParseResult r = parse(header("x y z reflectance i intensity rgb rgba class classification label",
                                             "4 4 4 4 4 2 4 4 1 1 4", "F F F F F U F U U U U", "1 1 1 1 1 1 1 1 1 1 1"));
    REQUIRE(r.error.ok());
    CHECK(r.header.fields[static_cast<size_t>(r.header.intensity)].name == "intensity");
    CHECK(r.header.colorSource == ColorSource::Rgba);
    CHECK(r.header.fields[static_cast<size_t>(r.header.color)].name == "rgba");
    CHECK(r.header.fields[static_cast<size_t>(r.header.label)].name == "label");
    CHECK(r.header.fields[3].role == FieldRole::None);  // reflectance is just another field
  }
  SECTION("fallbacks and separate r g b") {
    const HeaderParseResult r =
        parse(header("x y z r g b reflectance classification", "4 4 4 1 1 1 2 1", "F F F U U U U U", "1 1 1 1 1 1 1 1"));
    REQUIRE(r.error.ok());
    CHECK(r.header.colorSource == ColorSource::SeparateRgb);
    CHECK(r.header.fields[static_cast<size_t>(r.header.intensity)].name == "reflectance");
    CHECK(r.header.fields[static_cast<size_t>(r.header.label)].name == "classification");
  }
  SECTION("role fields that cannot be displayed are kept with a warning") {
    const HeaderParseResult r = parse(header("x y z intensity rgb r g b", "4 4 4 4 8 4 4 4", "F F F F F F F F", "1 1 1 2 1 1 1 1"));
    REQUIRE(r.error.ok());
    CHECK_FALSE(r.header.hasIntensity());  // COUNT 2
    CHECK_FALSE(r.header.hasColor());      // rgb F8, r g b not U1
    CHECK(r.header.warnings.size() == 5);
    CHECK(r.header.fields.size() == 8);
  }
  SECTION("names match case-insensitively; duplicates warn") {
    const HeaderParseResult r = parse(header("X Y Z Intensity Intensity _ _", "8 8 8 4 4 1 1", "F F F F F U U", "1 1 1 1 1 3 1"));
    REQUIRE(r.error.ok());
    CHECK(r.header.x == 0);
    CHECK(r.header.intensity == 3);
    REQUIRE(r.header.warnings.size() == 1);
    CHECK(r.header.warnings[0].code == HeaderWarningCode::DuplicateFieldName);
    CHECK(r.header.fields[5].role == FieldRole::Padding);
  }
  SECTION("integer coordinates") {
    const HeaderParseResult r = parse(header("x y z", "4 2 8", "I U U", "1 1 1"));
    REQUIRE(r.error.ok());
    CHECK(r.header.fields[0].type == ScalarType::Int32);
    CHECK(r.header.fields[1].type == ScalarType::UInt16);
    CHECK(r.header.fields[2].type == ScalarType::UInt64);
  }
}
