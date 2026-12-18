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
#include <unordered_set>
#include <vector>

#include "io/CloudHeader.hpp"
#include "pointloom/Facade.hpp"
#include "workspace/Scanner.hpp"
#include "workspace/Search.hpp"

namespace pointloom::workspace {

enum class MetaState : uint8_t { Pending, Ready, Failed };

struct WorkspaceGroup {
  uint32_t id = 0;            // 0 = Added Files, >= 1 = folder group
  std::string name;           // folder basename or "Added Files"
  std::filesystem::path root; // empty for Added Files
  std::string canonicalRoot;
  bool isAddedFiles = false;
};

struct FileEntry {
  FileId id = 0;
  uint32_t groupId = 1;
  std::string groupName;
  std::filesystem::path fullPath;
  std::string canonicalPath;
  std::string relativePath;  // UTF-8, '/'-separated
  std::string name;          // last path component
  std::string subfolder;     // relative directory; empty at the top level
  uint64_t fileBytes = 0;    // size when listed
  int64_t listedMtimeNs = 0;
  bool updateRevision(io::FileRevision revision);

  MetaState meta = MetaState::Pending;
  uint64_t headerBatchId = 0;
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

  const std::vector<WorkspaceGroup>& groups() const noexcept { return groups_; }
  const std::vector<std::string>& addedFileParents() const noexcept { return addedFileParents_; }
  const WorkspaceGroup* findGroup(uint32_t groupId) const noexcept;
  /// Adds a folder group (or returns the existing group id for the same canonical path).
  uint32_t addFolderGroup(std::filesystem::path root);
  /// Adds one external file into the "Added Files" group (or returns its existing FileId).
  FileId addExternalFile(const ListedFile& listed, std::filesystem::path fullPath, bool* existedOut = nullptr);
  /// Canonical path lookup across all groups.
  FileId idForCanonicalPath(const std::filesystem::path& fullPath) const;
  /// Returns the existing owner if another row already references the new target.
  FileId retargetAddedFile(FileEntry& entry, const std::string& target);

  /// Adds listed files that are not known yet (keeps the natural order).
  /// Returns the new entries' ids.
  std::vector<FileId> addListed(const std::vector<ListedFile>& files, uint32_t groupId = 1);

  struct MergeResult {
    std::vector<FileId> added;
    std::vector<FileId> changed;  // size or modification time differs from the last listing
    std::vector<FileId> removed;
  };
  /// Reconciles one folder group with a complete new listing (Reload Folder):
  /// files keep their FileId, other groups and Added Files are untouched.
  MergeResult mergeListing(const std::vector<ListedFile>& complete, uint32_t groupId = 1);

  /// Removes one file (single-file mode, the file disappeared).
  void remove(FileId id, bool userExcluded = false);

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
  FileEntry makeEntry(const ListedFile& listed, uint32_t groupId, const std::filesystem::path& fullPath);
  uint32_t groupOrder(uint32_t groupId) const noexcept;
  void pruneEmptyAddedGroup();
  void updateAddedFileParents();

  WorkspaceKind kind_ = WorkspaceKind::None;
  std::filesystem::path root_;
  std::vector<WorkspaceGroup> groups_;
  std::vector<std::string> addedFileParents_;
  uint32_t nextGroupId_ = 1;
  std::vector<FileEntry> files_;  // grouped, then natural order of relativePath
  std::unordered_map<FileId, size_t> indexById_;
  std::unordered_map<std::string, FileId> idByPath_;
  std::unordered_map<std::string, FileId> idByCanonicalPath_;
  std::unordered_set<std::string> excludedCanonicalPaths_;
  SearchQuery query_;
  std::vector<FileId> navigation_;
  std::unordered_map<FileId, int> navigationIndex_;
  FileId nextId_ = 1;
  uint64_t revision_ = 1;
};

}  // namespace pointloom::workspace
