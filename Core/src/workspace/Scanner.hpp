#pragma once

// Folder scanning (SPEC 8.3 "打开与扫描"). Runs on background threads and only
// reports results; the workspace model is updated on the main thread.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "io/PcdHeader.hpp"
#include "pointloom/Types.hpp"

namespace pointloom::workspace {

struct ListedFile {
  std::string relativePath;  // UTF-8, '/'-separated, relative to the scanned folder
  uint64_t size = 0;
  int64_t mtimeNs = 0;
};

/// `.pcd` in any letter case.
bool hasPcdExtension(std::string_view fileName) noexcept;

/// macOS package directories (`.app`, `.bundle`, ...): never scanned. The core
/// cannot ask the system, so this is a fixed list of extensions.
bool isPackageDirectory(std::string_view directoryName) noexcept;

/// Receives batches of listed files; `done` marks the last call. `complete`
/// is false when the walk stopped early (cancelled or an I/O error).
using ListingSink = std::function<void(std::vector<ListedFile>&& batch, bool done, bool complete)>;

/// Recursively lists the PCD files below `root`: skips entries starting with
/// '.', package directories and directories it may not read; does not follow
/// symbolic links to directories (links to files are listed). Polls `cancel`.
void walkFolder(const std::filesystem::path& root, const std::atomic<bool>& cancel, size_t batchSize,
                const ListingSink& sink);

struct HeaderReadResult {
  FileId id = 0;
  std::shared_ptr<const io::PcdHeader> header;  // set when the header is valid
  io::ReadError error;
  io::FileRevision revision;  // also set for invalid headers when the file could be stat'ed
};

/// Reads one header (stat + first few KB).
HeaderReadResult readHeaderFor(FileId id, const std::filesystem::path& path);

}  // namespace pointloom::workspace
