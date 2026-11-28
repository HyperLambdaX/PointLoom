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
    case ReadErrorCode::Cancelled: return "Cancelled";
    case ReadErrorCode::OutOfMemory: return "OutOfMemory";
    case ReadErrorCode::Internal: return "Internal";
  }
  return "Unknown";
}

const char* pcdWarningName(PcdWarningCode code) noexcept {
  switch (code) {
    case PcdWarningCode::UnknownKeyword: return "UnknownKeyword";
    case PcdWarningCode::DuplicateFieldName: return "DuplicateFieldName";
    case PcdWarningCode::FieldRoleIgnored: return "FieldRoleIgnored";
    case PcdWarningCode::FieldDropped: return "FieldDropped";
  }
  return "Unknown";
}

}  // namespace pointloom::io
