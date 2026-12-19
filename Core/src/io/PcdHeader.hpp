#pragma once

// PCD header parsing (SPEC 8.1, PCD format details). Behaviour follows PCL 1.15's
// reader where it is well defined, with two deliberate differences:
//   - an unknown header keyword is skipped with a warning (PCL stops parsing
//     the header there);
//   - an unknown DATA value is an error (PCL warns and goes on).
// VIEWPOINT is stored but never applied to the points, as in PCL.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "io/FileAccess.hpp"
#include "io/ReadError.hpp"
#include "io/Scalar.hpp"

namespace pointloom::io {

enum class PcdDataFormat : uint8_t { Ascii, Binary, BinaryCompressed };

enum class FieldRole : uint8_t { None, Padding, X, Y, Z, Intensity, Rgba, Rgb, Red, Green, Blue, Label };

/// Rgb16: separate 16-bit red, green, blue (LAS); 8-bit values are detected (SPEC 8.1).
enum class ColorSource : uint8_t { None, Rgba, Rgb, SeparateRgb, Rgb16 };

struct PcdField {
  std::string name;
  char typeChar = 'F';  // as written: 'I', 'U' or 'F'
  uint32_t size = 4;    // bytes per element
  uint32_t count = 1;   // elements per point
  ScalarType type = ScalarType::Float32;
  /// Byte offset inside an interleaved record (binary; ASCII after parsing).
  uint64_t recordOffset = 0;
  /// binary_compressed: offset of this field's block in the decompressed data.
  /// Padding fields ("_") occupy no space there (same as PCL).
  uint64_t planeOffset = 0;
  FieldRole role = FieldRole::None;

  bool isPadding() const noexcept { return name == "_"; }
  uint64_t elementBytes() const noexcept { return uint64_t{size} * count; }
};

struct PcdHeader {
  std::string version;  // as written; may be empty
  std::vector<PcdField> fields;
  uint64_t width = 0;
  uint64_t height = 0;
  uint64_t pointCount = 0;  // WIDTH x HEIGHT, cross-checked with POINTS
  /// tx ty tz qw qx qy qz. Stored, never applied to the points.
  std::array<double, 7> viewpoint{0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0};
  PcdDataFormat format = PcdDataFormat::Ascii;
  uint64_t dataOffset = 0;   // first byte after the DATA line
  uint64_t headerLines = 0;  // lines up to and including DATA
  uint64_t recordBytes = 0;  // sum of SIZE x COUNT over all fields
  uint64_t packedBytes = 0;  // same without padding fields (binary_compressed)
  uint32_t compressedBytes = 0;    // binary_compressed only
  uint32_t uncompressedBytes = 0;  // binary_compressed only
  FileRevision revision;     // set by readPcdHeader()

  // Field roles (indices into `fields`, -1 when absent).
  int x = -1, y = -1, z = -1;
  int intensity = -1;
  ColorSource colorSource = ColorSource::None;
  int color = -1;  // the rgba or rgb field
  int red = -1, green = -1, blue = -1;
  int label = -1;

  std::vector<HeaderWarning> warnings;

  bool hasIntensity() const noexcept { return intensity >= 0; }
  bool hasColor() const noexcept { return colorSource != ColorSource::None; }
  bool hasLabel() const noexcept { return label >= 0; }
};

// Hard limits that keep every size computation bounded.
inline constexpr uint64_t kMaxHeaderBytes = uint64_t{1} << 20;
inline constexpr uint64_t kMaxCloudPoints = 0xFFFFFFFFull;  // display indices are 32-bit
inline constexpr uint64_t kMaxRecordBytes = uint64_t{1} << 20;
inline constexpr size_t kMaxFields = 4096;

struct HeaderParseResult {
  PcdHeader header;
  ReadError error;
  /// The buffer ended before the header (or the binary_compressed size words)
  /// did; call again with more bytes.
  bool needMoreData = false;
};

/// Parses a header from the first `length` bytes of a file of `fileSize` bytes.
HeaderParseResult parsePcdHeader(const char* data, size_t length, uint64_t fileSize);

/// Stats `path` and reads its header (plus, for binary_compressed, the two
/// size words). Reads only the first few KB; never the point data. When the
/// file could be stat'ed, out.revision is set even if the header is invalid.
ReadError readPcdHeader(const std::filesystem::path& path, PcdHeader& out);

}  // namespace pointloom::io
