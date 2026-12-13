#include "io/ReadError.hpp"

namespace pointloom::io {

const char* readErrorName(ReadErrorCode code) noexcept {
  switch (code) {
    case ReadErrorCode::None: return "None";
    case ReadErrorCode::NotFound: return "NotFound";
    case ReadErrorCode::IoError: return "IoError";
    case ReadErrorCode::InvalidHeader: return "InvalidHeader";
    case ReadErrorCode::UnsupportedDataFormat: return "UnsupportedDataFormat";
    case ReadErrorCode::UnsupportedFieldType: return "UnsupportedFieldType";
    case ReadErrorCode::MissingCoordinates: return "MissingCoordinates";
    case ReadErrorCode::PointCountMismatch: return "PointCountMismatch";
    case ReadErrorCode::TooLarge: return "TooLarge";
    case ReadErrorCode::Truncated: return "Truncated";
    case ReadErrorCode::CorruptData: return "CorruptData";
    case ReadErrorCode::Stale: return "Stale";
    case ReadErrorCode::NotLas: return "NotLas";
    case ReadErrorCode::UnsupportedVersion: return "UnsupportedVersion";
    case ReadErrorCode::UnsupportedPointFormat: return "UnsupportedPointFormat";
    case ReadErrorCode::LazUnsupported: return "LazUnsupported";
    case ReadErrorCode::Cancelled: return "Cancelled";
    case ReadErrorCode::OutOfMemory: return "OutOfMemory";
    case ReadErrorCode::Internal: return "Internal";
  }
  return "Unknown";
}

const char* headerWarningName(HeaderWarningCode code) noexcept {
  switch (code) {
    case HeaderWarningCode::UnknownKeyword: return "UnknownKeyword";
    case HeaderWarningCode::DuplicateFieldName: return "DuplicateFieldName";
    case HeaderWarningCode::FieldRoleIgnored: return "FieldRoleIgnored";
    case HeaderWarningCode::FieldDropped: return "FieldDropped";
    case HeaderWarningCode::PointFormatVersion: return "PointFormatVersion";
    case HeaderWarningCode::VlrOverflow: return "VlrOverflow";
    case HeaderWarningCode::VlrSkipped: return "VlrSkipped";
    case HeaderWarningCode::EvlrSkipped: return "EvlrSkipped";
    case HeaderWarningCode::CrsInvalid: return "CrsInvalid";
    case HeaderWarningCode::ExtraBytesMismatch: return "ExtraBytesMismatch";
  }
  return "Unknown";
}

}  // namespace pointloom::io
