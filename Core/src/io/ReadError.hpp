#pragma once

// Structured reader errors and header warnings (SPEC 8.1). The core reports
// codes plus the offending token / line; the UI turns them into sentences.

#include <cstdint>
#include <string>

namespace pointloom::io {

enum class ReadErrorCode : uint8_t {
  None,
  NotFound,               // the file does not exist
  IoError,                // open/read/stat failed; see sysErrno
  InvalidHeader,          // malformed header line or value; see line / token
  UnsupportedDataFormat,  // DATA is not ascii / binary / binary_compressed
  UnsupportedFieldType,   // a SIZE / TYPE combination PCD does not define
  MissingCoordinates,     // no usable x, y, z fields (each needs COUNT 1)
  PointCountMismatch,     // WIDTH x HEIGHT differs from POINTS
  TooLarge,               // exceeds a hard limit (points, record size, header, budget)
  Truncated,              // the data area is shorter than the header promises
  CorruptData,            // malformed ASCII value, bad LZF stream, size mismatch
  Stale,                  // the file changed while it was being read
  NotLas,                 // a .las / .laz file without the "LASF" signature
  UnsupportedVersion,     // LAS version other than 1.2-1.4; token "major.minor"
  UnsupportedPointFormat, // LAS point format above 10; token is the format
  LazUnsupported,         // compressed LAS (LAZ): the header is read, the points are not
  Cancelled,
  OutOfMemory,
  Internal,
};

struct ReadError {
  ReadErrorCode code = ReadErrorCode::None;
  uint64_t line = 0;    // 1-based line number in the file, when known
  uint64_t offset = 0;  // byte offset in the file (or LZF stream), when known
  int sysErrno = 0;     // errno for IoError
  std::string token;    // offending keyword, value or field name, when known

  bool ok() const noexcept { return code == ReadErrorCode::None; }

  static ReadError make(ReadErrorCode code, std::string token = {}, uint64_t line = 0) {
    ReadError e;
    e.code = code;
    e.token = std::move(token);
    e.line = line;
    return e;
  }
};

/// Stable identifier of a code (for logs and tools such as cloudinfo).
const char* readErrorName(ReadErrorCode code) noexcept;

enum class HeaderWarningCode : uint8_t {
  // PCD
  UnknownKeyword,      // header keyword this reader does not know; the line was skipped
  DuplicateFieldName,  // the first field with this name is used
  FieldRoleIgnored,    // e.g. intensity with COUNT 2: kept in the field list, not displayed
  FieldDropped,        // COUNT 0: the field holds no data and was removed (as in PCL)
  // LAS (SPEC 8.1, LAS format details)
  PointFormatVersion,  // the point format is not defined for this LAS version; read anyway. token "1.2/6"
  VlrOverflow,         // a VLR runs past the point data; the remaining VLRs were not read
  VlrSkipped,          // a VLR (or the VLR area) beyond the size limit was not read; token = user id
  EvlrSkipped,         // an EVLR that could not be read or exceeds the limits; token = user id
  CrsInvalid,          // a coordinate system record could not be parsed; token = which one
  ExtraBytesMismatch,  // the Extra Bytes VLR does not match the record length; shown as raw bytes
};

struct HeaderWarning {
  HeaderWarningCode code = HeaderWarningCode::UnknownKeyword;
  uint64_t line = 0;
  std::string token;
};

const char* headerWarningName(HeaderWarningCode code) noexcept;

}  // namespace pointloom::io
