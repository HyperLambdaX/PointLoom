// Every documented difference from PCL 1.15's reader has a test here
// (SPEC 8.1, differences from PCL, items D1-D18). Section names carry the item
// numbers; keep the two lists in sync.

#include <catch_amalgamated.hpp>

#include <cstring>
#include <string>
#include <vector>

#include "io/CloudDecoder.hpp"
#include "io/PcdHeader.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

HeaderParseResult parse(const std::string& text) { return parsePcdHeader(text.data(), text.size(), text.size()); }

/// An x y z header (binary, two points) followed by its 24 data bytes.
std::string xyzFile(const std::string& extraLines = "", const std::string& data = "binary") {
  return "VERSION 0.7\nFIELDS x y z\nSIZE 4 4 4\nTYPE F F F\nCOUNT 1 1 1\nWIDTH 2\nHEIGHT 1\n"
         "VIEWPOINT 0 0 0 1 0 0 0\nPOINTS 2\n" +
         extraLines + "DATA " + data + "\n" + std::string(24, '\0');
}

std::string replaceOnce(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  REQUIRE(at != std::string::npos);
  text.replace(at, from.size(), to);
  return text;
}

/// An ASCII file with the given header lines and data lines.
std::string asciiFile(const std::string& fields, const std::string& sizes, const std::string& types,
                      const std::string& counts, uint64_t points, const std::string& data) {
  return "FIELDS " + fields + "\nSIZE " + sizes + "\nTYPE " + types + "\nCOUNT " + counts + "\nWIDTH " +
         std::to_string(points) + "\nHEIGHT 1\nPOINTS " + std::to_string(points) + "\nDATA ascii\n" + data;
}

DecodeResult decodeBytes(const TempDir& dir, const std::string& bytes, PcdHeader& header) {
  const auto path = dir.file("d.pcd");
  writeBytes(path, bytes);
  DisplayBuffers buffers;
  DecodeResult r = decodeFile(path, buffers, {}, &header);
  return r;
}

}  // namespace

TEST_CASE("Differences from PCL 1.15: header", "[pcd][pcl-differences]") {
  SECTION("D1 an unknown keyword is skipped with a warning") {
    const HeaderParseResult r = parse(xyzFile("SENSOR front 2\n"));
    REQUIRE(r.error.ok());
    REQUIRE(r.header.warnings.size() == 1);
    CHECK(r.header.warnings[0].code == HeaderWarningCode::UnknownKeyword);
    CHECK(r.header.warnings[0].token == "SENSOR");
    CHECK(r.header.pointCount == 2);  // the lines after it are still read
  }
  SECTION("D2 keywords and DATA values match whole words, case-sensitively") {
    const HeaderParseResult widths = parse(xyzFile("WIDTHS 5\n"));
    REQUIRE(widths.error.ok());
    CHECK(widths.header.width == 2);  // PCL would read WIDTHS as WIDTH 5
    CHECK(widths.header.warnings.size() == 1);
    const HeaderParseResult lower = parse(xyzFile("width 5\n"));
    REQUIRE(lower.error.ok());
    CHECK(lower.header.warnings.size() == 1);
    CHECK(parse(replaceOnce(xyzFile(), "DATA binary", "DATA binaryx")).error.code ==
          ReadErrorCode::UnsupportedDataFormat);
    CHECK(parse(replaceOnce(xyzFile(), "DATA binary", "DATA binary_compressedx")).error.code ==
          ReadErrorCode::UnsupportedDataFormat);
    CHECK(parse(replaceOnce(xyzFile(), "DATA binary", "DATA Binary")).error.code ==
          ReadErrorCode::UnsupportedDataFormat);
  }
  SECTION("D3 an unknown DATA value is an error") {
    const HeaderParseResult r = parse(replaceOnce(xyzFile(), "DATA binary", "DATA lzf"));
    CHECK(r.error.code == ReadErrorCode::UnsupportedDataFormat);
    CHECK(r.error.token == "lzf");
  }
  SECTION("D4 a repeated keyword is an error") {
    CHECK(parse(xyzFile("HEIGHT 1\n")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(xyzFile("FIELDS x y z\n")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(xyzFile("VERSION 0.7\n")).error.code == ReadErrorCode::InvalidHeader);
  }
  SECTION("D5 keywords may come in any order before DATA") {
    const std::string text =
        "POINTS 2\nCOUNT 1 1 1\nTYPE F F F\nVIEWPOINT 0 0 0 1 0 0 0\nSIZE 4 4 4\nHEIGHT 1\nFIELDS x y z\nWIDTH 2\n"
        "DATA binary\n" +
        std::string(24, '\0');
    const HeaderParseResult r = parse(text);
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 2);
    CHECK(r.header.fields[2].name == "z");
  }
  SECTION("D6 numbers are whole decimal numbers and each line has the right number of values") {
    CHECK(parse(replaceOnce(xyzFile(), "WIDTH 2", "WIDTH 2abc")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "WIDTH 2", "WIDTH 2 3")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "POINTS 2", "POINTS two")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "VIEWPOINT 0 0 0 1 0 0 0", "VIEWPOINT 0 0 0 1 0 0 0 9")).error.code ==
          ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "VIEWPOINT 0 0 0 1 0 0 0", "VIEWPOINT 0 0 0 1 0 0")).error.code ==
          ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "DATA binary", "DATA binary extra")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "TYPE F F F", "TYPE F FLOAT F")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "SIZE 4 4 4", "SIZE 4 4.0 4")).error.code == ReadErrorCode::InvalidHeader);
  }
  SECTION("D7 COUNT: negative or not a number is an error; 0 drops the field; x, y, z need COUNT 1") {
    CHECK(parse(replaceOnce(xyzFile(), "COUNT 1 1 1", "COUNT 1 -1 1")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(replaceOnce(xyzFile(), "COUNT 1 1 1", "COUNT 1 one 1")).error.code == ReadErrorCode::InvalidHeader);
    // COUNT 0 on x, y or z: error.
    for (const char* counts : {"COUNT 0 1 1", "COUNT 1 0 1", "COUNT 1 1 0"}) {
      CAPTURE(counts);
      CHECK(parse(replaceOnce(xyzFile(), "COUNT 1 1 1", counts)).error.code == ReadErrorCode::MissingCoordinates);
    }
    // COUNT other than 1 on x, y or z: error.
    CHECK(parse(replaceOnce(xyzFile(), "COUNT 1 1 1", "COUNT 1 3 1")).error.code == ReadErrorCode::MissingCoordinates);
    // COUNT 0 on another field: dropped with a warning, no space in the record.
    const std::string text =
        "FIELDS x junk y z\nSIZE 4 8 4 4\nTYPE F F F F\nCOUNT 1 0 1 1\nWIDTH 2\nHEIGHT 1\nPOINTS 2\nDATA binary\n" +
        std::string(24, '\0');
    const HeaderParseResult r = parse(text);
    REQUIRE(r.error.ok());
    REQUIRE(r.header.fields.size() == 3);
    CHECK(r.header.recordBytes == 12);
    CHECK(r.header.fields[1].name == "y");
    CHECK(r.header.fields[1].recordOffset == 4);
    REQUIRE(r.header.warnings.size() == 1);
    CHECK(r.header.warnings[0].code == HeaderWarningCode::FieldDropped);
    CHECK(r.header.warnings[0].token == "junk");
    CHECK(r.header.warnings[0].line == 4);
  }
  SECTION("D7 a dropped field decodes like PCL in binary and ASCII files") {
    TempDir dir;
    // Binary: x y z intensity, with a COUNT 0 field between z and intensity.
    std::string binary =
        "FIELDS x y z gone intensity\nSIZE 4 4 4 4 4\nTYPE F F F F F\nCOUNT 1 1 1 0 1\nWIDTH 2\nHEIGHT 1\nPOINTS 2\n"
        "DATA binary\n";
    const float values[8] = {1.0f, 2.0f, 3.0f, 40.0f, 5.0f, 6.0f, 7.0f, 80.0f};
    binary.append(reinterpret_cast<const char*>(values), sizeof(values));
    PcdHeader header;
    DisplayBuffers buffers;
    writeBytes(dir.file("b.pcd"), binary);
    DecodeResult r = decodeFile(dir.file("b.pcd"), buffers, {}, &header);
    REQUIRE(r.ok());
    CHECK(header.hasIntensity());
    const uint64_t first = r.indexMap.sourceRecord(0);
    CHECK(buffers.intensity[0] == (first == 0 ? 40.0f : 80.0f));
    // ASCII: the dropped field has no values on the line.
    const std::string ascii = asciiFile("x y z gone intensity", "4 4 4 4 4", "F F F F F", "1 1 1 0 1", 2,
                                        "1 2 3 40\n5 6 7 80\n");
    writeBytes(dir.file("a.pcd"), ascii);
    r = decodeFile(dir.file("a.pcd"), buffers, {}, &header);
    REQUIRE(r.ok());
    CHECK(r.stats.sourceBounds.max.x == 5.0);
  }
  SECTION("D8 SIZE / TYPE combinations PCD does not define are an error") {
    for (const char* sizes : {"SIZE 4 2 4", "SIZE 4 3 4", "SIZE 4 16 4"}) {
      CAPTURE(sizes);
      CHECK(parse(replaceOnce(xyzFile(), "SIZE 4 4 4", sizes)).error.code == ReadErrorCode::UnsupportedFieldType);
    }
    CHECK(parse(replaceOnce(xyzFile(), "TYPE F F F", "TYPE F X F")).error.code == ReadErrorCode::UnsupportedFieldType);
  }
  SECTION("D9 without POINTS the point count is WIDTH x HEIGHT") {
    const HeaderParseResult r = parse(replaceOnce(xyzFile(), "POINTS 2\n", ""));
    REQUIRE(r.error.ok());
    CHECK(r.header.pointCount == 2);
  }
  SECTION("D10 control bytes or a line that does not start with a keyword is an error; blank lines are skipped") {
    CHECK(parse(xyzFile("%%% oops\n")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(xyzFile("1.5 2.5\n")).error.code == ReadErrorCode::InvalidHeader);
    CHECK(parse(xyzFile(std::string("BAD\x01LINE\n", 9))).error.code == ReadErrorCode::InvalidHeader);
    const HeaderParseResult r = parse(xyzFile("\n   \n\t\r\n# comment\n"));
    REQUIRE(r.error.ok());
    CHECK(r.header.warnings.empty());
  }
  SECTION("D11 limits on the header, fields, record size and point count") {
    std::string big = "VERSION 0.7\n";
    while (big.size() <= kMaxHeaderBytes) big += "# padding padding padding padding padding padding padding\n";
    CHECK(parsePcdHeader(big.data(), big.size(), big.size() + 10).error.code == ReadErrorCode::TooLarge);

    std::string names = "x y z", sizes = "4 4 4", types = "F F F";
    for (size_t i = 3; i <= kMaxFields; ++i) {
      names += " f" + std::to_string(i);
      sizes += " 1";
      types += " U";
    }
    const std::string many = "FIELDS " + names + "\nSIZE " + sizes + "\nTYPE " + types + "\nWIDTH 0\nPOINTS 0\nDATA ascii\n";
    CHECK(parse(many).error.code == ReadErrorCode::TooLarge);  // 4097 fields

    const std::string wide = asciiFile("x y z h", "4 4 4 8", "F F F F", "1 1 1 200000", 0, "");
    CHECK(parse(wide).error.code == ReadErrorCode::TooLarge);  // 1.6 MB per point

    std::string huge = replaceOnce(xyzFile(), "WIDTH 2", "WIDTH 4294967296");
    huge = replaceOnce(huge, "POINTS 2\n", "");
    CHECK(parse(huge).error.code == ReadErrorCode::TooLarge);
    std::string wrap = replaceOnce(xyzFile(), "WIDTH 2", "WIDTH 18446744073709551615");
    wrap = replaceOnce(wrap, "HEIGHT 1", "HEIGHT 2");
    wrap = replaceOnce(wrap, "POINTS 2\n", "");
    CHECK(parse(wrap).error.code == ReadErrorCode::TooLarge);  // 64-bit overflow
    std::string overflow = replaceOnce(xyzFile(), "WIDTH 2", "WIDTH 65536");
    overflow = replaceOnce(overflow, "HEIGHT 1", "HEIGHT 65536");  // 2^32 in 32 bits would be 0
    overflow = replaceOnce(overflow, "POINTS 2", "POINTS 0");
    CHECK(parse(overflow).error.code == ReadErrorCode::PointCountMismatch);
  }
  SECTION("D12 field names for x, y, z and the display attributes match case-insensitively") {
    const HeaderParseResult r =
        parse(asciiFile("X Y Z Intensity RGB Label", "4 4 4 4 4 4", "F F F F U U", "1 1 1 1 1 1", 0, ""));
    REQUIRE(r.error.ok());
    CHECK(r.header.x == 0);
    CHECK(r.header.hasIntensity());
    CHECK(r.header.colorSource == ColorSource::Rgb);
    CHECK(r.header.hasLabel());
  }
}

TEST_CASE("Differences from PCL 1.15: data", "[pcd][pcl-differences]") {
  TempDir dir;
  PcdHeader header;

  SECTION("D13 binary_compressed sizes are checked before decompressing") {
    auto file = [](uint64_t points, uint32_t compressed, uint32_t uncompressed, size_t payload) {
      std::string f = "FIELDS x y z\nSIZE 4 4 4\nTYPE F F F\nWIDTH " + std::to_string(points) +
                      "\nHEIGHT 1\nDATA binary_compressed\n";
      f.append(reinterpret_cast<const char*>(&compressed), 4);
      f.append(reinterpret_cast<const char*>(&uncompressed), 4);
      f.append(payload, '\0');
      return f;
    };
    // Uncompressed size not N x 12: PCL warns and goes on.
    CHECK(parse(file(2, 10, 30, 10)).error.code == ReadErrorCode::CorruptData);
    // More than LZF can expand to (88x): PCL does not check.
    CHECK(parse(file(75, 10, 900, 10)).error.code == ReadErrorCode::CorruptData);
    CHECK(parse(file(70, 10, 840, 10)).error.ok());  // within the bound
  }
  SECTION("D14 an ASCII line with the wrong number of values is an error with its line number") {
    // Long enough values that the file still passes the minimum-size check.
    const DecodeResult r = decodeBytes(
        dir, asciiFile("x y z", "4 4 4", "F F F", "1 1 1", 3, "1.25 2.25 3.25\n4.25 5.25\n7.25 8.25 9.25\n"), header);
    CHECK(r.error.code == ReadErrorCode::CorruptData);
    CHECK(r.error.line == 10);  // 8 header lines, then the second data line
  }
  SECTION("D15 whitespace-only ASCII lines are skipped and do not count as points") {
    const DecodeResult r =
        decodeBytes(dir, asciiFile("x y z", "4 4 4", "F F F", "1 1 1", 3, "1 2 3\n  \n\t\r\n4 5 6\n\r\n7 8 9\n"), header);
    REQUIRE(r.ok());
    CHECK(r.stats.loadedPointCount == 3);
    CHECK(r.stats.sourceBounds.max.z == 9.0);
  }
  SECTION("D16 ASCII padding fields may have values or none") {
    const std::string fields = "x _ y z";
    const DecodeResult with = decodeBytes(dir, asciiFile(fields, "4 1 4 4", "F U F F", "1 2 1 1", 2, "1 0 0 2 3\n4 0 0 5 6\n"),
                                          header);
    REQUIRE(with.ok());
    CHECK(with.stats.sourceBounds.max.z == 6.0);
    const DecodeResult without = decodeBytes(dir, asciiFile(fields, "4 1 4 4", "F U F F", "1 2 1 1", 2, "1 2 3\n4 5 6\n"),
                                             header);
    REQUIRE(without.ok());
    CHECK(without.stats.sourceBounds.max.z == 6.0);
  }
  SECTION("D17 a float rgb written as digits is read as the bit pattern") {
    // 4294901760 = 0xFFFF0000 (red, alpha 255; a NaN bit pattern as a float).
    // 2.3509886e-38 is the float whose bits are 0x00FFFFFF... (white without alpha).
    float white;
    const uint32_t whiteBits = 0x00FFFFFFu;
    std::memcpy(&white, &whiteBits, 4);
    char token[32];
    std::snprintf(token, sizeof(token), "%.9g", static_cast<double>(white));
    const std::string data = std::string("1 2 3 4294901760\n4 5 6 ") + token + "\n";
    const auto path = dir.file("rgb.pcd");
    writeBytes(path, asciiFile("x y z rgb", "4 4 4 4", "F F F F", "1 1 1 1", 2, data));
    DisplayBuffers buffers;
    const DecodeResult r = decodeFile(path, buffers, {}, &header);
    REQUIRE(r.ok());
    for (uint64_t d = 0; d < 2; ++d) {
      const Rgba8 c = buffers.rgba[d];
      if (r.indexMap.sourceRecord(d) == 0) {
        CHECK((c.r == 255 && c.g == 0 && c.b == 0 && c.a == 255));
      } else {
        CHECK((c.r == 255 && c.g == 255 && c.b == 255));
      }
    }
  }
  SECTION("D18 ASCII values must be complete numbers that fit their type") {
    auto u1 = [&](const std::string& value) {
      return decodeBytes(dir, asciiFile("x y z intensity", "4 4 4 1", "F F F U", "1 1 1 1", 1, "1 2 3 " + value + "\n"),
                         header)
          .error.code;
    };
    CHECK(u1("300") == ReadErrorCode::CorruptData);  // PCL wraps around
    CHECK(u1("-1") == ReadErrorCode::CorruptData);
    CHECK(u1("nan") == ReadErrorCode::CorruptData);  // PCL reads 0
    CHECK(u1("inf") == ReadErrorCode::CorruptData);
    CHECK(u1("3.0") == ReadErrorCode::None);  // a float that fits is accepted, like PCL
    CHECK(u1("255") == ReadErrorCode::None);
    const ReadErrorCode trailing =
        decodeBytes(dir, asciiFile("x y z", "4 4 4", "F F F", "1 1 1", 1, "1.5abc 2 3\n"), header).error.code;
    CHECK(trailing == ReadErrorCode::CorruptData);  // PCL reads 1.5
  }
}
