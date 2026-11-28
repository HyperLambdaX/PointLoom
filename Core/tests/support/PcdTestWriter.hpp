#pragma once

// Test-only PCD writer: any field layout, the three DATA formats, LF or CRLF,
// optional COUNT / POINTS / WIDTH lines, extra header lines. binary_compressed
// uses liblzf (the reference implementation, test-only per SPEC 4) and lays
// the data out like PCL: one block per non-padding field.
//
// This writer shares assumptions with the reader, so the PCL / Open3D
// fixtures (tests/fixtures/) are the independent check of the format.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "io/PcdHeader.hpp"

namespace pointloom::test {

struct TestField {
  std::string name;
  char type = 'F';
  uint32_t size = 4;
  uint32_t count = 1;
};

struct PcdSpec {
  std::vector<TestField> fields;
  uint64_t width = 0;
  uint64_t height = 1;
  io::PcdDataFormat format = io::PcdDataFormat::Binary;
  bool crlf = false;
  bool writeVersion = true;
  bool writeCount = true;
  bool writeWidthHeight = true;
  bool writePoints = true;
  /// ASCII: write tokens for "_" fields (what PCL's reader expects; PCL's
  /// writer leaves them out).
  bool asciiPaddingTokens = true;
  /// ASCII: write F4 "rgb"/"rgba" as the float value instead of the uint32
  /// bit pattern (what older PCL versions did).
  bool asciiPackedColorAsFloat = false;
  std::string viewpoint = "0 0 0 1 0 0 0";
  std::vector<std::string> extraHeaderLines;  // inserted before DATA

  uint64_t pointCount() const noexcept { return width * height; }
};

/// Value of element `element` of field `field` in record `record`. For F4
/// fields named rgb / rgba the value is the packed uint32 (0xAARRGGBB),
/// stored as the float's bit pattern.
using ValueFn = std::function<double(uint64_t record, size_t field, uint32_t element)>;

/// Complete file contents.
std::string buildPcd(const PcdSpec& spec, const ValueFn& value);

/// Streams the file to disk (for large performance files).
void writePcd(const std::filesystem::path& path, const PcdSpec& spec, const ValueFn& value);

void writeBytes(const std::filesystem::path& path, const std::string& bytes);
std::string readBytes(const std::filesystem::path& path);

/// Moves the modification time forward so a rewrite is always detectable.
void bumpModificationTime(const std::filesystem::path& path);

/// liblzf compression of `data` (test-only reference implementation).
std::string lzfCompress(const std::string& data);

/// A fresh directory under the system temp dir, removed on destruction.
class TempDir {
 public:
  TempDir();
  ~TempDir();
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  const std::filesystem::path& path() const noexcept { return path_; }
  std::filesystem::path file(const std::string& name) const { return path_ / name; }

 private:
  std::filesystem::path path_;
};

}  // namespace pointloom::test
