#pragma once

// File access for readers (SPEC 8.1, file reading, ADR-015): sequential pread()
// in chunks, never mmap, plus the file revision used to detect files that
// change while they are read.

#include <cstddef>
#include <cstdint>
#include <filesystem>

#include "io/ReadError.hpp"

namespace pointloom::io {

/// sourceRevision = file size + modification time (SPEC 8.1).
struct FileRevision {
  uint64_t size = 0;
  int64_t mtimeNs = 0;  // file_time_type ticks converted to nanoseconds

  friend bool operator==(const FileRevision&, const FileRevision&) = default;
};

/// Stats `path`. On failure returns NotFound or IoError in `error`.
FileRevision statRevision(const std::filesystem::path& path, ReadError& error);

/// Read-only file descriptor (RAII). Never writes to the file.
class ReadOnlyFile {
 public:
  ReadOnlyFile() = default;
  ~ReadOnlyFile();
  ReadOnlyFile(const ReadOnlyFile&) = delete;
  ReadOnlyFile& operator=(const ReadOnlyFile&) = delete;
  ReadOnlyFile(ReadOnlyFile&& other) noexcept;
  ReadOnlyFile& operator=(ReadOnlyFile&& other) noexcept;

  /// Opens `path` for reading. Returns NotFound / IoError on failure.
  ReadError open(const std::filesystem::path& path);
  bool isOpen() const noexcept { return fd_ >= 0; }
  void close() noexcept;

  /// Reads up to `bytes` at `offset` (retrying short reads and EINTR).
  /// Returns the number of bytes read; fewer than requested means end of
  /// file. Sets `error` (IoError) on a read failure.
  size_t readAt(uint64_t offset, void* dst, size_t bytes, ReadError& error) const;

 private:
  int fd_ = -1;
};

}  // namespace pointloom::io
