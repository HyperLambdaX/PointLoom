#include "workspace/Workspace.hpp"

#include <algorithm>
#include <system_error>
#include <unordered_set>
#include <utility>

#include "workspace/NaturalSort.hpp"

namespace pointloom::workspace {
namespace {

std::string canonicalKey(const std::filesystem::path& p) {
  std::error_code ec;
  const auto canon = std::filesystem::weakly_canonical(p, ec);
  return (ec ? p.lexically_normal() : canon).string();
}

std::string folderDisplayName(const std::filesystem::path& root) {
  std::string n = root.filename().string();
  if (n.empty()) n = root.parent_path().filename().string();
  if (n.empty()) n = root.string();
  return n;
}

}  // namespace

bool FileEntry::updateRevision(io::FileRevision revision) {
  const bool reappeared = meta == MetaState::Failed && metaError.code == io::ReadErrorCode::NotFound;
  if (!reappeared && revision == io::FileRevision{fileBytes, listedMtimeNs}) return false;
  fileBytes = revision.size;
  listedMtimeNs = revision.mtimeNs;
  return true;
}

void Workspace::reset(WorkspaceKind kind, std::filesystem::path root) {
  kind_ = kind;
  root_ = std::move(root);
  groups_.clear();
  addedFileParents_.clear();
  nextGroupId_ = 1;
  if (kind != WorkspaceKind::None && !root_.empty()) {
    WorkspaceGroup g;
    g.id = nextGroupId_++;
    g.name = folderDisplayName(root_);
    g.root = root_;
    g.canonicalRoot = canonicalKey(root_);
    g.isAddedFiles = false;
    groups_.push_back(std::move(g));
  }
  files_.clear();
  indexById_.clear();
  idByPath_.clear();
  idByCanonicalPath_.clear();
  excludedCanonicalPaths_.clear();
  query_ = {};
  navigation_.clear();
  navigationIndex_.clear();
  touch();
}

const WorkspaceGroup* Workspace::findGroup(uint32_t groupId) const noexcept {
  for (const auto& g : groups_) {
    if (g.id == groupId) return &g;
  }
  return nullptr;
}

uint32_t Workspace::groupOrder(uint32_t groupId) const noexcept {
  if (groupId == 0) return 0xFFFFFFFFu;  // Added Files always last
  for (uint32_t i = 0; i < groups_.size(); ++i) {
    if (groups_[i].id == groupId) return i;
  }
  return 0xFFFFFFFEu;
}

uint32_t Workspace::addFolderGroup(std::filesystem::path root) {
  const std::string key = canonicalKey(root);
  if (kind_ == WorkspaceKind::SingleFile) kind_ = WorkspaceKind::Folder;
  for (const auto& g : groups_) {
    if (!g.isAddedFiles && g.canonicalRoot == key) return g.id;
  }
  WorkspaceGroup g;
  g.id = nextGroupId_++;
  g.name = folderDisplayName(root);
  g.root = std::move(root);
  g.canonicalRoot = key;
  g.isAddedFiles = false;
  auto addedIt = std::find_if(groups_.begin(), groups_.end(), [](const WorkspaceGroup& x) { return x.isAddedFiles; });
  groups_.insert(addedIt, std::move(g));
  touch();
  return nextGroupId_ - 1;
}

FileId Workspace::idForCanonicalPath(const std::filesystem::path& fullPath) const {
  const auto it = idByCanonicalPath_.find(canonicalKey(fullPath));
  if (it == idByCanonicalPath_.end()) return 0;
  return indexById_.count(it->second) != 0 ? it->second : 0;
}

FileId Workspace::retargetAddedFile(FileEntry& entry, const std::string& target) {
  const auto owner = idByCanonicalPath_.find(target);
  // Stat results arrive one at a time. During a swap the previous owner
  // may already point elsewhere, with its own result still in the queue.
  if (owner != idByCanonicalPath_.end()) {
    const auto* other = find(owner->second);
    if (other && canonicalKey(other->fullPath) == target) return other->id;
  }
  const auto previous = idByCanonicalPath_.find(entry.canonicalPath);
  if (previous != idByCanonicalPath_.end() && previous->second == entry.id) {
    idByCanonicalPath_.erase(previous);
  }
  entry.canonicalPath = target;
  idByCanonicalPath_[target] = entry.id;
  updateAddedFileParents();
  return entry.id;
}

FileEntry Workspace::makeEntry(const ListedFile& listed, uint32_t groupId, const std::filesystem::path& fullPath) {
  FileEntry e;
  e.groupId = groupId;
  if (const WorkspaceGroup* g = findGroup(groupId)) {
    e.groupName = g->name;
  } else if (groupId == 0) {
    e.groupName = "Added Files";
  }
  e.fullPath = fullPath;
  e.canonicalPath = canonicalKey(fullPath);
  e.relativePath = listed.relativePath;
  const size_t slash = e.relativePath.rfind('/');
  e.name = slash == std::string::npos ? e.relativePath : e.relativePath.substr(slash + 1);
  e.subfolder = slash == std::string::npos ? std::string() : e.relativePath.substr(0, slash);
  e.fileBytes = listed.size;
  e.listedMtimeNs = listed.mtimeNs;

  auto [it, inserted] = idByCanonicalPath_.try_emplace(e.canonicalPath, nextId_);
  if (inserted) ++nextId_;
  e.id = it->second;
  if (groupId == 1) idByPath_[e.relativePath] = e.id;
  return e;
}

FileId Workspace::addExternalFile(const ListedFile& listed, std::filesystem::path fullPath, bool* existedOut) {
  excludedCanonicalPaths_.erase(canonicalKey(fullPath));
  if (const FileId existing = idForCanonicalPath(fullPath); existing != 0 && indexById_.count(existing) != 0) {
    if (existedOut) *existedOut = true;
    return existing;
  }
  if (existedOut) *existedOut = false;
  if (findGroup(0) == nullptr) {
    WorkspaceGroup g;
    g.id = 0;
    g.name = "Added Files";
    g.isAddedFiles = true;
    groups_.push_back(std::move(g));
  }
  files_.push_back(makeEntry(listed, 0, fullPath));
  updateAddedFileParents();
  const FileId id = files_.back().id;
  indexById_[id] = files_.size() - 1;
  rebuild();
  return id;
}

std::vector<FileId> Workspace::addListed(const std::vector<ListedFile>& files, uint32_t groupId) {
  const WorkspaceGroup* g = findGroup(groupId);
  const std::filesystem::path base = g != nullptr ? g->root : root_;
  std::vector<FileId> added;
  for (const ListedFile& f : files) {
    const std::filesystem::path full = base / std::filesystem::path(f.relativePath);
    if (excludedCanonicalPaths_.count(canonicalKey(full)) != 0) continue;
    if (const FileId existing = idForCanonicalPath(full); existing != 0 && indexById_.count(existing) != 0) continue;
    files_.push_back(makeEntry(f, groupId, full));
    indexById_[files_.back().id] = files_.size() - 1;
    added.push_back(files_.back().id);
  }
  if (!added.empty()) rebuild();
  return added;
}

Workspace::MergeResult Workspace::mergeListing(const std::vector<ListedFile>& complete, uint32_t groupId) {
  MergeResult r;
  const WorkspaceGroup* g = findGroup(groupId);
  const std::filesystem::path base = g != nullptr ? g->root : root_;

  std::unordered_set<std::string> present;
  present.reserve(complete.size());
  for (const ListedFile& f : complete) present.insert(f.relativePath);

  std::vector<FileEntry> kept;
  kept.reserve(files_.size());
  for (FileEntry& e : files_) {
    if (e.groupId == groupId && present.count(e.relativePath) == 0) {
      r.removed.push_back(e.id);
    } else {
      kept.push_back(std::move(e));
    }
  }
  files_ = std::move(kept);
  indexById_.clear();
  for (size_t i = 0; i < files_.size(); ++i) indexById_[files_[i].id] = i;

  for (const ListedFile& f : complete) {
    const std::filesystem::path full = base / std::filesystem::path(f.relativePath);
    if (excludedCanonicalPaths_.count(canonicalKey(full)) != 0) continue;
    const FileId known = idForCanonicalPath(full);
    if (known != 0 && indexById_.count(known) != 0) {
      FileEntry& e = files_[indexById_[known]];
      if (e.updateRevision({f.size, f.mtimeNs})) r.changed.push_back(e.id);
      continue;
    }
    files_.push_back(makeEntry(f, groupId, full));
    indexById_[files_.back().id] = files_.size() - 1;
    r.added.push_back(files_.back().id);
  }
  rebuild();
  return r;
}

void Workspace::pruneEmptyAddedGroup() {
  const bool hasAdded = std::any_of(files_.begin(), files_.end(), [](const FileEntry& e) { return e.groupId == 0; });
  if (!hasAdded) {
    groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [](const WorkspaceGroup& g) { return g.isAddedFiles; }),
                  groups_.end());
  }
}

void Workspace::remove(FileId id, bool userExcluded) {
  auto it = indexById_.find(id);
  if (it == indexById_.end()) return;
  if (userExcluded && !files_[it->second].canonicalPath.empty()) {
    excludedCanonicalPaths_.insert(files_[it->second].canonicalPath);
  }
  const bool addedFile = files_[it->second].groupId == 0;
  files_.erase(files_.begin() + static_cast<std::ptrdiff_t>(it->second));
  if (addedFile) updateAddedFileParents();
  pruneEmptyAddedGroup();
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
  if (!entry.fullPath.empty()) return entry.fullPath;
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
  return stillPresent.empty() ? 0 : stillPresent.front();
}

void Workspace::updateAddedFileParents() {
  addedFileParents_.clear();
  std::unordered_set<std::string> parents;
  for (const auto& entry : files_) {
    if (entry.groupId != 0) continue;
    const auto parent = entry.fullPath.parent_path();
    if (!parent.empty() && parents.insert(canonicalKey(parent)).second) {
      addedFileParents_.push_back(parent.string());
    }
    // A symlink target may be written in a different directory. Compare
    // canonical parents so aliases such as /var and /private/var count once.
    const auto target = std::filesystem::path(entry.canonicalPath).parent_path().string();
    if (!target.empty() && parents.insert(target).second) addedFileParents_.push_back(target);
  }
}

void Workspace::rebuild() {
  std::sort(files_.begin(), files_.end(), [this](const FileEntry& a, const FileEntry& b) {
    const uint32_t ga = groupOrder(a.groupId);
    const uint32_t gb = groupOrder(b.groupId);
    if (ga != gb) return ga < gb;
    return naturalLess(a.relativePath, b.relativePath);
  });
  indexById_.clear();
  navigation_.clear();
  navigationIndex_.clear();
  for (size_t i = 0; i < files_.size(); ++i) {
    FileEntry& e = files_[i];
    indexById_[e.id] = i;
    e.matches.clear();
    if (matchesAll(query_, e.relativePath)) {
      e.matches = nameMatches(query_, e.name);
      navigationIndex_[e.id] = navigation_.size();
      navigation_.push_back(e.id);
    }
  }
  touch();
}

}  // namespace pointloom::workspace
