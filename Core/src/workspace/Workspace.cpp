#include "workspace/Workspace.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "workspace/NaturalSort.hpp"

namespace pointloom::workspace {

void Workspace::reset(WorkspaceKind kind, std::filesystem::path root) {
  kind_ = kind;
  root_ = std::move(root);
  files_.clear();
  indexById_.clear();
  idByPath_.clear();
  query_ = {};
  navigation_.clear();
  navigationIndex_.clear();
  touch();
}

FileEntry Workspace::makeEntry(const ListedFile& listed) {
  FileEntry e;
  e.relativePath = listed.relativePath;
  const size_t slash = e.relativePath.rfind('/');
  e.name = slash == std::string::npos ? e.relativePath : e.relativePath.substr(slash + 1);
  e.subfolder = slash == std::string::npos ? std::string() : e.relativePath.substr(0, slash);
  e.fileBytes = listed.size;
  e.listedMtimeNs = listed.mtimeNs;
  // The same relative path keeps its FileId for the life of the workspace.
  auto [it, inserted] = idByPath_.try_emplace(e.relativePath, nextId_);
  if (inserted) ++nextId_;
  e.id = it->second;
  return e;
}

std::vector<FileId> Workspace::addListed(const std::vector<ListedFile>& files) {
  std::vector<FileId> added;
  for (const ListedFile& f : files) {
    if (const FileId known = idForRelativePath(f.relativePath); known != 0 && indexById_.count(known) != 0) continue;
    files_.push_back(makeEntry(f));
    indexById_[files_.back().id] = files_.size() - 1;
    added.push_back(files_.back().id);
  }
  if (!added.empty()) rebuild();
  return added;
}

Workspace::MergeResult Workspace::mergeListing(const std::vector<ListedFile>& complete) {
  MergeResult r;
  std::unordered_set<std::string> present;
  present.reserve(complete.size());
  for (const ListedFile& f : complete) present.insert(f.relativePath);

  std::vector<FileEntry> kept;
  kept.reserve(files_.size());
  for (FileEntry& e : files_) {
    if (present.count(e.relativePath) == 0) {
      r.removed.push_back(e.id);
    } else {
      kept.push_back(std::move(e));
    }
  }
  files_ = std::move(kept);
  indexById_.clear();
  for (size_t i = 0; i < files_.size(); ++i) indexById_[files_[i].id] = i;

  for (const ListedFile& f : complete) {
    const FileId known = idForRelativePath(f.relativePath);
    if (known != 0 && indexById_.count(known) != 0) {
      FileEntry& e = files_[indexById_[known]];
      const bool reappeared = e.meta == MetaState::Failed && e.metaError.code == io::ReadErrorCode::NotFound;
      if (reappeared || e.fileBytes != f.size || e.listedMtimeNs != f.mtimeNs) {
        e.fileBytes = f.size;
        e.listedMtimeNs = f.mtimeNs;
        r.changed.push_back(e.id);
      }
      continue;
    }
    files_.push_back(makeEntry(f));
    indexById_[files_.back().id] = files_.size() - 1;
    r.added.push_back(files_.back().id);
  }
  rebuild();
  return r;
}

void Workspace::remove(FileId id) {
  auto it = indexById_.find(id);
  if (it == indexById_.end()) return;
  files_.erase(files_.begin() + static_cast<std::ptrdiff_t>(it->second));
  rebuild();
}

FileEntry* Workspace::find(FileId id) noexcept {
  auto it = indexById_.find(id);
  return it == indexById_.end() ? nullptr : &files_[it->second];
}

const FileEntry* Workspace::find(FileId id) const noexcept {
  auto it = indexById_.find(id);
  return it == indexById_.end() ? nullptr : &files_[it->second];
}

FileId Workspace::idForRelativePath(std::string_view relativePath) const noexcept {
  auto it = idByPath_.find(std::string(relativePath));
  return it == idByPath_.end() ? 0 : it->second;
}

std::filesystem::path Workspace::absolutePath(const FileEntry& entry) const {
  return root_ / std::filesystem::path(entry.relativePath);
}

void Workspace::setQuery(std::string_view utf8) {
  query_ = parseQuery(utf8);
  rebuild();
}

int Workspace::navigationIndex(FileId id) const noexcept {
  auto it = navigationIndex_.find(id);
  return it == navigationIndex_.end() ? -1 : it->second;
}

FileId Workspace::neighbor(FileId current, int step) const noexcept {
  if (navigation_.empty()) return 0;
  const int index = navigationIndex(current);
  if (index < 0) return step >= 0 ? navigation_.front() : navigation_.back();
  const int last = static_cast<int>(navigation_.size()) - 1;
  const int target = std::clamp(index + step, 0, last);
  return navigation_[static_cast<size_t>(target)];
}

FileId Workspace::replacementFor(FileId removed, const std::vector<FileId>& oldNavigation,
                                 const std::vector<FileId>& stillPresent) const noexcept {
  auto present = [&](FileId id) {
    return std::find(stillPresent.begin(), stillPresent.end(), id) != stillPresent.end();
  };
  const auto pos = std::find(oldNavigation.begin(), oldNavigation.end(), removed);
  if (pos == oldNavigation.end()) return navigation_.empty() ? 0 : navigation_.front();
  for (auto it = pos + 1; it != oldNavigation.end(); ++it) {
    if (present(*it)) return *it;
  }
  for (auto it = pos; it != oldNavigation.begin();) {
    --it;
    if (present(*it)) return *it;
  }
  // All the old neighbours disappeared (for example a folder-wide rename).
  return stillPresent.empty() ? 0 : stillPresent.front();
}

void Workspace::rebuild() {
  std::sort(files_.begin(), files_.end(),
            [](const FileEntry& a, const FileEntry& b) { return naturalLess(a.relativePath, b.relativePath); });
  indexById_.clear();
  navigation_.clear();
  navigationIndex_.clear();
  for (size_t i = 0; i < files_.size(); ++i) {
    FileEntry& e = files_[i];
    indexById_[e.id] = i;
    if (matchesAll(query_, e.relativePath)) {
      e.matches = nameMatches(query_, e.name);
      navigationIndex_[e.id] = static_cast<int>(navigation_.size());
      navigation_.push_back(e.id);
    } else {
      e.matches.clear();
    }
  }
  touch();
}

}  // namespace pointloom::workspace
