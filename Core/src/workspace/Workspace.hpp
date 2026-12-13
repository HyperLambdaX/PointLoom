#pragma once

// The workspace model (SPEC 8.3): the files of the open folder (or the one
// open file), their stable FileIds, the search and the resulting navigation
// list. Main thread only; scanning and loading feed it through events.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "io/CloudHeader.hpp"
#include "pointloom/Facade.hpp"
#include "workspace/Scanner.hpp"
#include "workspace/Search.hpp"

namespace pointloom::workspace {

enum class MetaState : uint8_t { Pending, Ready, Failed };

struct FileEntry {
  FileId id = 0;
  std::string relativePath;  // UTF-8, '/'-separated
  std::string name;          // last path component
  std::string subfolder;     // relative directory; empty at the top level
  uint64_t fileBytes = 0;    // size when listed
  int64_t listedMtimeNs = 0;

  MetaState meta = MetaState::Pending;
  std::shared_ptr<const io::CloudHeader> header;  // when meta == Ready
  io::ReadError metaError;                      // when meta == Failed
  io::FileRevision metaRevision;                // revision of the last header read

  // The last decode of this file failed; retried only once the file changed.
  bool loadFailed = false;
  io::ReadError loadError;
  io::FileRevision loadFailedRevision;

  bool precisionWarning = false;    // known after a load: coarse source quantization
  std::vector<MatchRange> matches;  // of the current query in `name`
};

class Workspace {
 public:
  /// Clears the files. FileIds are never reused within one Workspace object.
  void reset(WorkspaceKind kind, std::filesystem::path root);

  WorkspaceKind kind() const noexcept { return kind_; }
  const std::filesystem::path& root() const noexcept { return root_; }
  size_t fileCount() const noexcept { return files_.size(); }
  /// Every file, matching the search or not, in natural order.
  const std::vector<FileEntry>& files() const noexcept { return files_; }

  /// Adds listed files that are not known yet (keeps the natural order).
  /// Returns the new entries' ids.
  std::vector<FileId> addListed(const std::vector<ListedFile>& files);

  struct MergeResult {
    std::vector<FileId> added;
    std::vector<FileId> changed;  // size or modification time differs from the last listing
    std::vector<FileId> removed;
  };
  /// Reconciles with a complete new listing (Reload Folder): files keep their
  /// FileId by relative path, new files are added, missing ones removed.
  MergeResult mergeListing(const std::vector<ListedFile>& complete);

  /// Removes one file (single-file mode, the file disappeared).
  void remove(FileId id);

  FileEntry* find(FileId id) noexcept;
  const FileEntry* find(FileId id) const noexcept;
  FileId idForRelativePath(std::string_view relativePath) const noexcept;
  std::filesystem::path absolutePath(const FileEntry& entry) const;

  void setQuery(std::string_view utf8);
  const SearchQuery& query() const noexcept { return query_; }

  /// Files matching the query, in natural order (the navigation list).
  const std::vector<FileId>& navigation() const noexcept { return navigation_; }
  /// 0-based position in the navigation list, or -1.
  int navigationIndex(FileId id) const noexcept;
  /// 0-based position among all files (natural order), or -1.
  int fileIndex(FileId id) const noexcept {
    const auto it = indexById_.find(id);
    return it == indexById_.end() ? -1 : static_cast<int>(it->second);
  }
  /// The neighbour `step` positions away in the navigation list; stops at the
  /// ends (returns `current`). With `current` not in the list: the first
  /// entry for step > 0, the last for step < 0.
  FileId neighbor(FileId current, int step) const noexcept;
  /// Which file to select when `removed` (in the old navigation order) goes
  /// away: the next remaining one, else the previous one, else the first new match.
  FileId replacementFor(FileId removed, const std::vector<FileId>& oldNavigation,
                        const std::vector<FileId>& stillPresent) const noexcept;

  /// Changes whenever the rows the App shows change.
  uint64_t revision() const noexcept { return revision_; }
  void touch() noexcept { ++revision_; }

 private:
  void rebuild();  // sort, index and filter after any change to files_ or the query
  FileEntry makeEntry(const ListedFile& listed);

  WorkspaceKind kind_ = WorkspaceKind::None;
  std::filesystem::path root_;
  std::vector<FileEntry> files_;  // natural order of relativePath
  std::unordered_map<FileId, size_t> indexById_;
  std::unordered_map<std::string, FileId> idByPath_;
  SearchQuery query_;
  std::vector<FileId> navigation_;
  std::unordered_map<FileId, int> navigationIndex_;
  FileId nextId_ = 1;
  uint64_t revision_ = 1;
};

}  // namespace pointloom::workspace
