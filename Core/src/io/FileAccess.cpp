#include "io/FileAccess.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <limits>
#include <system_error>
#include <utility>

namespace pointloom::io {

FileRevision statRevision(const std::filesystem::path& path, ReadError& error) {
  namespace fs = std::filesystem;
  FileRevision rev;
  std::error_code ec;
  const auto status = fs::status(path, ec);
  if (ec || !fs::exists(status)) {
    error = ReadError::make(ec && ec != std::errc::no_such_file_or_directory ? ReadErrorCode::IoError
                                                                               : ReadErrorCode::NotFound);
    error.sysErrno = ec.value();
    return rev;
  }
  if (!fs::is_regular_file(status)) {
    error = ReadError::make(ReadErrorCode::IoError);
    error.sysErrno = EISDIR;
    return rev;
  }
  const uintmax_t size = fs::file_size(path, ec);
  if (ec) {
    error = ReadError::make(ReadErrorCode::IoError);
    error.sysErrno = ec.value();
    return rev;
  }
  const auto mtime = fs::last_write_time(path, ec);
  if (ec) {
    error = ReadError::make(ReadErrorCode::IoError);
    error.sysErrno = ec.value();
    return rev;
  }
  rev.size = static_cast<uint64_t>(size);
  rev.mtimeNs = static_cast<int64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count());
  error = ReadError{};
  return rev;
}

ReadOnlyFile::~ReadOnlyFile() { close(); }

ReadOnlyFile::ReadOnlyFile(ReadOnlyFile&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

ReadOnlyFile& ReadOnlyFile::operator=(ReadOnlyFile&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = std::exchange(other.fd_, -1);
  }
  return *this;
}

ReadError ReadOnlyFile::open(const std::filesystem::path& path) {
  close();
  int fd = -1;
  do {
    fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  } while (fd < 0 && errno == EINTR);
  if (fd < 0) {
    ReadError e = ReadError::make(errno == ENOENT ? ReadErrorCode::NotFound : ReadErrorCode::IoError);
    e.sysErrno = errno;
    return e;
  }
  fd_ = fd;
  return {};
}

void ReadOnlyFile::close() noexcept {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
}

size_t ReadOnlyFile::readAt(uint64_t offset, void* dst, size_t bytes, ReadError& error) const {
  auto* out = static_cast<unsigned char*>(dst);
  size_t done = 0;
  // pread takes ssize_t-sized requests; stay well below that and below 2 GiB
  // per call, which some kernels cap.
  constexpr size_t kMaxRequest = size_t{1} << 30;
  while (done < bytes) {
    if (offset + done > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) break;
    const size_t want = std::min(bytes - done, kMaxRequest);
    const ssize_t got = ::pread(fd_, out + done, want, static_cast<off_t>(offset + done));
    if (got < 0) {
      if (errno == EINTR) continue;
      error = ReadError::make(ReadErrorCode::IoError);
      error.sysErrno = errno;
      error.offset = offset + done;
      return done;
    }
    if (got == 0) break;  // end of file
    done += static_cast<size_t>(got);
  }
  return done;
}

}  // namespace pointloom::io
