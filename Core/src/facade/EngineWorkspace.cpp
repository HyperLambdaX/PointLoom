// Engine: workspace, scanning, refresh and navigation (SPEC 8.3).

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <iterator>
#include <system_error>

#include "facade/EngineImpl.hpp"
#include "pointloom/render/ColorTables.hpp"

namespace pointloom {
namespace {

namespace fs = std::filesystem;

constexpr double kSwitchDebounceSeconds = 0.080;  // SPEC 8.3: leading-edge debounce
constexpr size_t kListingBatch = 256;
constexpr size_t kHeaderBatch = 32;

OpenResult openError(const std::error_code& ec) {
  if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) return OpenResult::AccessDenied;
  if (ec == std::errc::no_such_file_or_directory) return OpenResult::NotFound;
  return OpenResult::Failed;
}

// The App passes UTF-8; on macOS the native narrow path encoding is UTF-8 too.
fs::path pathFromUtf8(const char* utf8) { return fs::path(std::string(utf8)); }

bool contains(const std::vector<FileId>& ids, FileId id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

}  // namespace

// ---- Opening ----------------------------------------------------------------------

OpenResult Engine::Impl::openFolder(const char* utf8Path) {
  if (shutDown_ || utf8Path == nullptr || *utf8Path == '\0') return OpenResult::Failed;
  const fs::path path = pathFromUtf8(utf8Path);
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (status.type() == fs::file_type::not_found) return OpenResult::NotFound;
  if (ec) return openError(ec);
  if (!fs::is_directory(status)) return OpenResult::NotAFolder;
  { fs::directory_iterator probe(path, ec); }  // may we list it?
  if (ec) return openError(ec);

  beginWorkspace(WorkspaceKind::Folder, path);
  autoSelectAfterWalk_ = true;  // show the first file once the listing is complete
  startWalk(false);
  return OpenResult::Opened;
}

OpenResult Engine::Impl::openFile(const char* utf8Path) {
  if (shutDown_ || utf8Path == nullptr || *utf8Path == '\0') return OpenResult::Failed;
  const fs::path path = pathFromUtf8(utf8Path);
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (status.type() == fs::file_type::not_found) return OpenResult::NotFound;
  if (ec) return openError(ec);
  if (!fs::is_regular_file(status)) return OpenResult::NotAFile;
  {
    io::ReadOnlyFile probe;  // may we read it?
    const io::ReadError e = probe.open(path);
    if (e.code == io::ReadErrorCode::NotFound) return OpenResult::NotFound;
    if (!e.ok()) return e.sysErrno == EACCES || e.sysErrno == EPERM ? OpenResult::AccessDenied : OpenResult::Failed;
  }

  workspace::ListedFile listed;
  listed.relativePath = path.filename().string();
  listed.size = fs::file_size(path, ec);
  const auto mtime = fs::last_write_time(path, ec);
  if (!ec) {
    listed.mtimeNs = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count());
  }
  const fs::path folder = path.parent_path();
  beginWorkspace(WorkspaceKind::SingleFile, folder.empty() ? fs::path(".") : folder);
  singleFileName_ = listed.relativePath;
  const std::vector<FileId> ids = workspace_.addListed({listed});
  if (!ids.empty()) navigate(ids.front(), SwitchCamera::Policy);
  markUiChanged();
  return OpenResult::Opened;
}

OpenResult Engine::Impl::addFile(const char* utf8Path, bool overlayInViewport) {
  if (shutDown_ || utf8Path == nullptr || *utf8Path == '\0') return OpenResult::Failed;
  if (workspace_.kind() == WorkspaceKind::None) return openFile(utf8Path);

  const fs::path path = pathFromUtf8(utf8Path);
  // A replaced or broken symlink can no longer be found by its previous target.
  FileId dropped = 0;
  for (const auto& entry : workspace_.files()) {
    if (entry.groupId == 0 && entry.fullPath == path) {
      dropped = entry.id;
      break;
    }
  }
  const auto missing = [&] {
    const auto* entry = workspace_.find(dropped ? dropped : workspace_.idForCanonicalPath(path));
    if (entry && entry->groupId == 0) removeFile(entry->id, /*userExcluded=*/false);
    return OpenResult::NotFound;
  };
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (status.type() == fs::file_type::not_found) return missing();
  if (ec) return openError(ec);
  if (!fs::is_regular_file(status)) return OpenResult::NotAFile;
  {
    io::ReadOnlyFile probe;
    const io::ReadError e = probe.open(path);
    if (e.code == io::ReadErrorCode::NotFound) return missing();
    if (!e.ok()) return e.sysErrno == EACCES || e.sysErrno == EPERM ? OpenResult::AccessDenied : OpenResult::Failed;
  }

  workspace::ListedFile listed;
  listed.relativePath = path.filename().string();
  listed.size = fs::file_size(path, ec);
  if (ec) return ec == std::errc::no_such_file_or_directory ? missing() : openError(ec);
  const auto mtime = fs::last_write_time(path, ec);
  if (ec) return ec == std::errc::no_such_file_or_directory ? missing() : openError(ec);
  listed.mtimeNs = static_cast<int64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count());

  bool existed = dropped != 0;
  FileId id = existed ? dropped : workspace_.addExternalFile(listed, path, &existed);
  if (existed) {
    pendingStats_.erase(id);  // the drop observed a newer state than an outstanding stat
    const auto target = fs::canonical(path, ec);
    if (ec) return ec == std::errc::no_such_file_or_directory ? missing() : openError(ec);
    id = refreshFile(*workspace_.find(id), {listed.size, listed.mtimeNs}, target.string());
  } else {
    scheduleHeaderReads({id});
  }

  if (overlayInViewport) {
    if (!overlay()) enterOverlayMode();
    if (displayed_ && id != selected_) pendingOutsideViewCheck_.insert(id);
    if (id != selected_) {
      setVisible(id, true);
      if (auto it = overlayClouds_.find(id); it != overlayClouds_.end()) {
        if (pendingOutsideViewCheck_.erase(id) > 0 && viewport_.valid() &&
            !boundsVisibleInFrustum(it->second.stats.robustBounds)) {
          raiseToast(ToastKind::AddedOutsideView);
        }
      }
    }
  }
  markUiChanged();
  return OpenResult::Opened;
}

OpenResult Engine::Impl::addFolder(const char* utf8Path, bool overlayInViewport) {
  if (shutDown_ || utf8Path == nullptr || *utf8Path == '\0') return OpenResult::Failed;
  if (workspace_.kind() == WorkspaceKind::None) return openFolder(utf8Path);

  const fs::path path = pathFromUtf8(utf8Path);
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (status.type() == fs::file_type::not_found) return OpenResult::NotFound;
  if (ec) return openError(ec);
  if (!fs::is_directory(status)) return OpenResult::NotAFolder;
  { fs::directory_iterator probe(path, ec); }
  if (ec) return openError(ec);

  const uint32_t groupId = workspace_.addFolderGroup(path);
  if (groupId == 1) singleFileName_.clear();  // explicitly adding the enclosing folder expands it
  if (overlayInViewport && !overlay()) enterOverlayMode();
  if (walking_) {
    pendingWalkGroups_.push_back(PendingWalk{groupId, false, overlayInViewport});
  } else {
    startWalk(false, groupId, overlayInViewport);
  }
  markUiChanged();
  return OpenResult::Opened;
}

void Engine::Impl::removeFile(FileId id, bool userExcluded, FileId duplicateOwner) {
  if (shutDown_ || id == 0 || workspace_.find(id) == nullptr) return;
  const std::vector<FileId> oldNavigation = workspace_.navigation();
  const std::vector<FileId> oldRows = rowOrder();

  const bool transferVisibility = duplicateOwner && overlay() && isVisible(id);
  if (duplicateOwner && overlayVisible_.count(id)) overlayVisible_.insert(duplicateOwner);
  invalidateFile(id);
  if (LoadJob* job = liveJobFor(id)) cancelJob(*job);
  pendingOutsideViewCheck_.erase(id);
  visible_.erase(id);
  overlayVisible_.erase(id);
  retryVisible_.erase(id);
  sweepJobs();

  workspace_.remove(id, userExcluded);

  // Admit a replacement only after releasing the old cloud and its budget.
  if (duplicateOwner && selected_ == id) {
    navigate(duplicateOwner, SwitchCamera::KeepView, /*debounce=*/false);
  } else if (transferVisibility) {
    setVisible(duplicateOwner, true);
  } else if (selected_ == id) {
    const FileId replacement = overlay() ? nearestVisible(oldRows, id)
                                         : workspace_.replacementFor(id, oldNavigation, workspace_.navigation());
    if (replacement != 0) {
      navigate(replacement, SwitchCamera::Policy, /*debounce=*/false);
    } else {
      dropLoadRequests();
      selected_ = 0;
      requested_ = 0;
    }
  }
  if (displayed_ && displayed_->file == id && (selected_ == 0 || overlay())) {
    releaseCloud(*displayed_);
    displayed_.reset();
  }
  if (workspace_.fileCount() == 0 && workspace_.groups().empty()) {
    beginWorkspace(WorkspaceKind::None, {});
    return;
  }
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  jobEnded();
}

void Engine::Impl::clearWorkspace() {
  if (shutDown_) return;
  beginWorkspace(WorkspaceKind::None, {});
}

void Engine::Impl::beginWorkspace(WorkspaceKind kind, const fs::path& root, bool keepDisplayed) {
  ++workspaceEpoch_;
  timers_.cancel(TimerKind::FolderRefresh);  // a change in the old folder
  folderDirtySince_.reset();
  folderDirtyDuringWalk_ = false;
  ++viewRequestId_;
  abandonPick();
  pickingPivot_ = false;
  cancelCompressedRead();
  pickedPoint_ = {};
  activePickInspectId_ = 0;
  pivotInspectId_ = 0;
  if (scanCancel_) scanCancel_->store(true, std::memory_order_relaxed);
  scanCancel_.reset();
  if (syntheticCancel_) syntheticCancel_->store(true, std::memory_order_relaxed);
  syntheticLoading_ = false;
  dropLoadRequests();
  // Every job of the old workspace: an in-flight one finishes as cancelled
  // and returns its memory; cached clouds belong to the old file ids.
  for (auto& job : jobs_) cancelJob(*job);
  sweepJobs();
  dropCache(false);
  prefetchSkipped_.clear();
  outcomes_.clear();
  if (displayed_ && !keepDisplayed) {
    releaseCloud(*displayed_);
    displayed_.reset();
  }
  // A new workspace starts with no visible clouds; the mode stays (SPEC 8.3).
  releaseOverlayClouds(/*keepInCache=*/false);
  visible_.clear();
  overlayVisible_.clear();
  retryVisible_.clear();
  if (carry_ && carry_->cloud) releaseCloud(*carry_->cloud);
  carry_.reset();

  workspace_.reset(kind, root);
  singleFileName_.clear();
  pendingStats_.clear();
  walking_ = false;
  autoSelectAfterWalk_ = false;
  refreshListing_.clear();
  pendingWalkGroups_.clear();
  pendingOutsideViewCheck_.clear();
  pendingHeaderReads_ = 0;
  selected_ = 0;
  requested_ = 0;
  failedFile_ = 0;
  failure_ = FileError::None;
  failureBytes_ = 0;
  cancelledStatus_ = false;
  cameraFile_.reset();
  fittedBounds_ = {};
  lastDirection_ = 1;
  lastSwitchAt_ = -1.0e9;  // switches in the old workspace do not debounce this one
  markUiChanged();
  requestRedraw();
}

// ---- Scanning -------------------------------------------------------------------

void Engine::Impl::startWalk(bool refresh, uint32_t groupId, bool overlayOnScan) {
  // A completed group's pending header reads still belong to the workspace.
  if (walking_ && scanCancel_) scanCancel_->store(true, std::memory_order_relaxed);
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  scanCancel_ = cancel;
  const uint64_t scanId = ++scanId_;
  const uint64_t epoch = workspaceEpoch_;
  const workspace::WorkspaceGroup* grp = workspace_.findGroup(groupId);
  const fs::path root = (grp != nullptr && !grp->root.empty()) ? grp->root : workspace_.root();
  walking_ = true;
  overlayOnScan_ = overlayOnScan;
  refreshListing_.clear();
  const bool submitted = io_->submit([this, root, epoch, scanId, groupId, refresh, cancel] {
    workspace::walkFolder(root, *cancel, kListingBatch,
                          [&](std::vector<workspace::ListedFile>&& batch, bool done, bool complete) {
                            ScanListed ev;
                            ev.epoch = epoch;
                            ev.scanId = scanId;
                            ev.groupId = groupId;
                            ev.refresh = refresh;
                            ev.done = done;
                            ev.complete = complete;
                            ev.files = std::move(batch);
                            events_.push(std::move(ev));
                            notifier_.signalPendingWork();
                          });
  });
  if (!submitted) walking_ = false;
  markUiChanged();
}

void Engine::Impl::schedulePendingHeaders() {
  // A refresh cancels the previous walk's header batches, including those
  // for entries whose size and modification time have not changed.
  std::vector<FileId> pending;
  for (const auto& entry : workspace_.files()) {
    if (entry.meta == workspace::MetaState::Pending) pending.push_back(entry.id);
  }
  scheduleHeaderReads(pending);
}

void Engine::Impl::scheduleHeaderReads(const std::vector<FileId>& ids) {
  for (size_t begin = 0; begin < ids.size(); begin += kHeaderBatch) {
    const uint64_t batchId = ++headerBatchId_;
    std::vector<std::pair<FileId, fs::path>> batch;
    for (size_t k = begin; k < std::min(ids.size(), begin + kHeaderBatch); ++k) {
      if (workspace::FileEntry* e = workspace_.find(ids[k])) {
        e->headerBatchId = batchId;
        batch.emplace_back(e->id, workspace_.absolutePath(*e));
      }
    }
    if (batch.empty()) continue;
    const uint64_t epoch = workspaceEpoch_;
    const std::shared_ptr<std::atomic<bool>> cancel = scanCancel_;
    const bool submitted = io_->submit([this, epoch, batchId, cancel, batch = std::move(batch)] {
      HeadersRead ev;
      ev.epoch = epoch;
      ev.scanId = batchId;
      for (const auto& [id, path] : batch) {
        if (cancel && cancel->load(std::memory_order_relaxed)) break;
        ev.results.push_back(workspace::readHeaderFor(id, path));
      }
      events_.push(std::move(ev));
      notifier_.signalPendingWork();
    });
    if (submitted) ++pendingHeaderReads_;
  }
}

void Engine::Impl::handleEvent(ScanListed& e) {
  if (e.epoch != workspaceEpoch_ || e.scanId != scanId_) return;
  if (e.refresh) {
    refreshListing_.insert(refreshListing_.end(), std::make_move_iterator(e.files.begin()),
                           std::make_move_iterator(e.files.end()));
    if (!e.done) return;
    walking_ = false;
    std::vector<workspace::ListedFile> listing = std::move(refreshListing_);
    refreshListing_.clear();
    if (e.complete) {
      applyRefresh(listing, e.groupId);
    } else {
      workspace_.addListed(listing, e.groupId);  // partial walk: add, never remove
      schedulePendingHeaders();
    }
  } else {
    const std::vector<FileId> added = workspace_.addListed(e.files, e.groupId);
    scheduleHeaderReads(added);
    // addFolder already switched modes at drop time. A later choice wins.
    if (overlayOnScan_ && overlay() && !e.files.empty()) {
      const workspace::WorkspaceGroup* grp = workspace_.findGroup(e.groupId);
      const fs::path base = (grp != nullptr && !grp->root.empty()) ? grp->root : workspace_.root();
      for (const auto& f : e.files) {
        const FileId id = workspace_.idForCanonicalPath(base / fs::path(f.relativePath));
        if (id == 0 || workspace_.find(id) == nullptr) continue;
        if (id != selected_) {
          if (displayed_) pendingOutsideViewCheck_.insert(id);
          setVisible(id, true);
          if (auto ov = overlayClouds_.find(id); ov != overlayClouds_.end() &&
              pendingOutsideViewCheck_.erase(id) > 0 && viewport_.valid()) {
            const Bounds3d b = ov->second.stats.robustBounds;
            if (!boundsVisibleInFrustum(b)) raiseToast(ToastKind::AddedOutsideView);
          }
        }
      }
    }
  }

  // A refresh can supersede the initial listing, including a Browse Enclosing Folder.
  if (carry_) adoptCarry();
  if (e.done) {
    walking_ = false;
    finishCarry();
    if (autoSelectAfterWalk_ && selected_ == 0 && !workspace_.navigation().empty()) {
      navigate(workspace_.navigation().front(), SwitchCamera::Policy, /*debounce=*/false);
    }
    autoSelectAfterWalk_ = false;
    if (!pendingWalkGroups_.empty()) {
      const PendingWalk next = pendingWalkGroups_.front();
      pendingWalkGroups_.erase(pendingWalkGroups_.begin());
      startWalk(next.refresh, next.groupId, next.overlayOnScan);
    } else if (folderDirtyDuringWalk_) {
      folderDirtyDuringWalk_ = false;
      if (workspace_.kind() != WorkspaceKind::None) {
        const double t = now();
        folderDirtySince_ = t;
        timers_.schedule(TimerKind::FolderRefresh, t + kFolderRefreshSettleSeconds);
      }
    }
  }
  markUiChanged();
}

void Engine::Impl::handleEvent(HeadersRead& e) {
  if (e.epoch != workspaceEpoch_) return;
  if (pendingHeaderReads_ > 0) --pendingHeaderReads_;
  for (workspace::HeaderReadResult& r : e.results) {
    workspace::FileEntry* entry = workspace_.find(r.id);
    if (entry == nullptr || entry->meta != workspace::MetaState::Pending || entry->headerBatchId != e.scanId) continue;
    entry->metaRevision = r.revision;
    if (entry->loadFailed && r.revision != entry->loadFailedRevision) entry->loadFailed = false;
    if (r.error.ok()) {
      entry->meta = workspace::MetaState::Ready;
      entry->header = std::move(r.header);
      entry->metaError = {};
      markIfUnsupported(*entry);
    } else {
      entry->meta = workspace::MetaState::Failed;
      entry->metaError = r.error;
      entry->header.reset();
    }
  }
  workspace_.touch();
  markUiChanged();
  schedulePrefetch();  // a neighbour's header may have just arrived
}

// ---- Reload Folder and Browse Enclosing Folder ---------------------------------------

void Engine::Impl::reloadFolder() {
  timers_.cancel(TimerKind::FolderRefresh);
  folderDirtySince_.reset();
  folderDirtyDuringWalk_ = false;
  // A watch root is not necessarily a directory the user asked us to enumerate.
  if (!singleFileName_.empty()) startStatCheck(workspace_.idForRelativePath(singleFileName_), true);
  if (workspace_.findGroup(0)) {
    for (const auto& entry : workspace_.files()) {
      if (entry.groupId == 0) startStatCheck(entry.id, true);
    }
  }
  // A refresh can replace earlier refreshes, but must not cancel or replay a
  // viewport drop: only the drop's own batches should enable their layers.
  std::erase_if(pendingWalkGroups_, [](const PendingWalk& walk) { return walk.refresh; });
  const bool finishDropsFirst = walking_ && (overlayOnScan_ || !pendingWalkGroups_.empty());
  uint32_t firstGroup = 0;
  for (const auto& g : workspace_.groups()) {
    if (g.isAddedFiles || (g.id == 1 && !singleFileName_.empty())) continue;
    if (!finishDropsFirst && firstGroup == 0) {
      firstGroup = g.id;
    } else {
      pendingWalkGroups_.push_back(PendingWalk{g.id, true});
    }
  }
  if (firstGroup != 0) startWalk(true, firstGroup);
}

void Engine::Impl::invalidateFile(FileId id) {
  pendingStats_.erase(id);
  evictCached(id);
  releaseOverlayCloud(id, false);
  // Let reloadChangedFiles decide whether a requested job already has the new revision.
  if (LoadJob* job = liveJobFor(id); job && id != requested_) cancelJob(*job);
  prefetchSkipped_.erase(id);
  // An external layer may otherwise be parked back in the cache if the
  // user cancels or switches away before its replacement finishes.
  const auto* entry = workspace_.find(id);
  if (entry && entry->groupId == 0 && displayed_ && displayed_->file == id) {
    discardPendingPick();
    releaseCloud(*displayed_);
    displayed_.reset();
  }
  invalidatePickedPoint(id);
}

FileId Engine::Impl::refreshFile(workspace::FileEntry& entry, io::FileRevision revision, const std::string& target) {
  const FileId id = entry.id;
  const bool targetChanged = entry.groupId == 0 && !target.empty() && target != entry.canonicalPath;
  if (targetChanged) {
    const FileId owner = workspace_.retargetAddedFile(entry, target);
    if (owner != id) {
      removeFile(id, /*userExcluded=*/false, owner);
      return owner;
    }
    // Different targets can have identical sizes and modification times.
    if (auto* job = liveJobFor(id)) cancelJob(*job);
  }
  if (!entry.updateRevision(revision) && !targetChanged) {
    if (entry.id == selected_ && cancelledStatus_ && requested_ == 0) {
      // The listing may already describe the replacement while the last
      // displayed revision still predates the cancelled reload.
      if (displayed_ && displayed_->file == entry.id) {
        reloadChangedFiles({});
      } else {
        navigate(entry.id, SwitchCamera::Policy, /*debounce=*/false);
      }
    }
    return id;
  }
  invalidateFile(id);
  entry.meta = workspace::MetaState::Pending;
  entry.header.reset();
  scheduleHeaderReads({id});
  reloadChangedFiles({id});
  return id;
}

void Engine::Impl::applyRefresh(const std::vector<workspace::ListedFile>& listing, uint32_t groupId) {
  const std::vector<FileId> oldNavigation = workspace_.navigation();
  const std::vector<FileId> oldRows = rowOrder();
  const workspace::Workspace::MergeResult r = workspace_.mergeListing(listing, groupId);

  // Removed and changed files: their cached clouds and loads are out of date.
  for (FileId id : r.changed) invalidateFile(id);
  // Removed visible clouds leave the visible set (SPEC 8.3).
  for (FileId id : r.removed) {
    invalidateFile(id);
    pendingOutsideViewCheck_.erase(id);
    visible_.erase(id);
    overlayVisible_.erase(id);
    retryVisible_.erase(id);
  }
  sweepJobs();
  prefetchSkipped_.clear();

  // The selected file disappeared: select its neighbour (SPEC 8.3); in overlay
  // mode the active cloud passes to the nearest visible one (SPEC 8.8).
  if (selected_ != 0 && contains(r.removed, selected_)) {
    const FileId replacement = overlay() ? nearestVisible(oldRows, selected_)
                                         : workspace_.replacementFor(selected_, oldNavigation, workspace_.navigation());
    if (replacement != 0) {
      navigate(replacement, SwitchCamera::Policy, /*debounce=*/false);
    } else {
      dropLoadRequests();
      selected_ = 0;
      requested_ = 0;
    }
  }
  // With a replacement selected, the old cloud stays (dimmed) until the new
  // one is ready; with none, a cloud whose file is gone goes now.
  if (displayed_ && selected_ == 0 && workspace_.find(displayed_->file) == nullptr) {
    releaseCloud(*displayed_);  // deferred until the GPU is done with it
    displayed_.reset();
  }

  // New, changed and interrupted entries all need headers.
  for (FileId id : r.changed) {
    if (workspace::FileEntry* e = workspace_.find(id)) {
      e->meta = workspace::MetaState::Pending;
      e->header.reset();
    }
  }
  schedulePendingHeaders();
  reloadChangedFiles(r.changed);
}

void Engine::Impl::reloadChangedFiles(const std::vector<FileId>& changed) {
  // The file on screen changed on disk: reload it. A file that failed is
  // retried if it changed.
  if (selected_ != 0 && requested_ == 0) {
    const workspace::FileEntry* e = workspace_.find(selected_);
    const bool shown = displayed_ && displayed_->file == selected_;
    const bool needsReload = shown && e && displayed_->revision != io::FileRevision{e->fileBytes, e->listedMtimeNs};
    if (needsReload || (e && e->groupId == 0 && contains(changed, selected_))) {
      requested_ = selected_;
      cancelledStatus_ = false;
      switchedAt_ = now();
      timers_.schedule(TimerKind::LoadProgress, switchedAt_ + kLoadProgressDelaySeconds);
      raiseToast(ToastKind::FileReloaded);
      requestLoad(selected_, SwitchCamera::Policy, true);
    } else if (e != nullptr && failedFile_ == selected_ && contains(changed, selected_)) {
      navigate(selected_, SwitchCamera::Policy, /*debounce=*/false);
    }
  } else if (selected_ != 0 && requested_ == selected_ && contains(changed, selected_)) {
    if (const workspace::FileEntry* e = workspace_.find(selected_)) {
      const LoadJob* job = liveJobFor(selected_);
      const bool alreadyAtListed = job != nullptr && job->header &&
                                   job->header->revision().size == e->fileBytes &&
                                   job->header->revision().mtimeNs == e->listedMtimeNs;
      if (!alreadyAtListed) requestLoad(selected_, job != nullptr ? job->camera : SwitchCamera::Policy, true);
    }
  }
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  jobEnded();  // prefetch what changed
}

void Engine::Impl::browseEnclosingFolder() {
  if (workspace_.kind() != WorkspaceKind::SingleFile) return;
  Carry carry;
  carry.relativePath = singleFileName_;
  if (displayed_ && displayed_->file == workspace_.idForRelativePath(singleFileName_)) {
    carry.cloud = std::move(displayed_);
    displayed_.reset();
  }
  const fs::path folder = workspace_.root();
  const Bounds3d framing = fittedBounds_;
  beginWorkspace(WorkspaceKind::Folder, folder);
  if (carry.cloud) fittedBounds_ = framing;
  carry_ = std::move(carry);
  autoSelectAfterWalk_ = true;
  startWalk(false);
}

void Engine::Impl::adoptCarry() {
  const FileId id = workspace_.idForRelativePath(carry_->relativePath);
  if (id == 0 || workspace_.find(id) == nullptr) return;
  Carry carry = std::move(*carry_);
  carry_.reset();
  autoSelectAfterWalk_ = false;
  if (!carry.cloud) {
    navigate(id, SwitchCamera::Policy, /*debounce=*/false);
    return;
  }
  // The file stays on screen: no reload, no camera change.
  ++viewRequestId_;
  selected_ = id;
  if (overlay()) visible_.insert(id);  // the active cloud is always visible
  carry.cloud->file = id;
  carry.cloud->epoch = workspaceEpoch_;
  displayed_ = std::move(carry.cloud);
  cameraFile_ = id;
  startStatCheck(id, false);  // it may have changed meanwhile
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::finishCarry() {
  if (!carry_) return;
  if (carry_->cloud) releaseCloud(*carry_->cloud);  // the file is gone
  carry_.reset();
}

// ---- Search, selection and navigation ---------------------------------------------

void Engine::Impl::setQuery(const char* utf8) {
  workspace_.setQuery(utf8);
  // Single mode: keep the current file if it still matches, else take the
  // first result. Overlay mode: the active cloud and the visible ones stay;
  // the visible ones that do not match are pinned at the top (SPEC 8.3).
  if (!overlay() && (selected_ == 0 || workspace_.navigationIndex(selected_) < 0) &&
      !workspace_.navigation().empty()) {
    navigate(workspace_.navigation().front(), SwitchCamera::Policy);
  }
  markUiChanged();
}

void Engine::Impl::selectFile(FileId id, bool fitActive) {
  // Clicking the file that is already selected selects it again (SPEC 8.3): it
  // is checked on disk, or loaded at once when it is not on screen. That is not
  // a switch, so it neither waits for the debounce nor delays the next switch.
  if (workspace_.find(id) == nullptr) return;
  // Overlay mode: a hidden file becomes visible too, unless it cannot load in
  // full next to the visible ones; then the active cloud stays (SPEC 8.8).
  if (overlay() && !isVisible(id) && !visible_.empty() && !fitsAlongsideVisible(id)) {
    raiseToast(ToastKind::NotEnoughMemory);
    return;
  }
  navigate(id, fitActive ? SwitchCamera::Fit : SwitchCamera::Policy, /*debounce=*/id != selected_);
}

void Engine::Impl::step(int direction, SwitchCamera camera) {
  if (overlay()) {
    overlayStep(direction, camera);
    return;
  }
  const FileId target = workspace_.neighbor(selected_, direction);
  if (target != 0 && target != selected_) navigate(target, camera);
}

void Engine::Impl::navigate(FileId target, SwitchCamera camera, bool debounce) {
  if (workspace_.find(target) == nullptr) return;
  // The direction of the move orders the prefetch (SPEC 8.4).
  const int from = workspace_.navigationIndex(selected_);
  const int to = workspace_.navigationIndex(target);
  if (from >= 0 && to >= 0 && from != to) lastDirection_ = to > from ? 1 : -1;
  ++viewRequestId_;
  abandonPick();  // a pick for the previous request must not change the new view (SPEC 7.3)
  if (overlay() && visible_.insert(target).second) workspace_.touch();  // the active cloud is always visible
  selected_ = target;
  cancelledStatus_ = false;
  failedFile_ = 0;
  failureBytes_ = 0;
  prefetchSkipped_.clear();
  markUiChanged();
  requestRedraw();
  const double t = now();
  // Loads for other files become prefetches of the new neighbours, or stop.
  retargetJobs(target);

  if (displayed_ && displayed_->file == target) {
    // A double-click on the row of the cloud on screen frames it and says so
    // (SPEC 8.7). The double-click's first click has usually shown the file
    // already, so this is the common path, not only a click on the current row.
    if (camera == SwitchCamera::Fit && fitActive(false)) raiseToast(ToastKind::Framed);
    // Being reloaded because it changed on disk: let that load finish.
    if (requested_ == target) return;
    // Already on screen: nothing to load, but it may have changed (SPEC 8.3).
    dropLoadRequests();
    requested_ = 0;
    if (debounce) lastSwitchAt_ = t;
    startStatCheck(target, false);
    jobEnded();
    return;
  }

  switchedAt_ = t;
  // Leading-edge debounce: a single switch loads at once; quick repeated
  // switches load only the last file, 80 ms after the switching stops.
  // Switches the engine makes itself neither wait nor delay the user's next one.
  const bool leadingEdge = !debounce || t - lastSwitchAt_ >= kSwitchDebounceSeconds;
  if (debounce) lastSwitchAt_ = t;
  if (overlay()) {
    // The cloud that was active stays drawn while it is visible (SPEC 8.8).
    parkDisplayed();
    if (auto it = overlayClouds_.find(target); it != overlayClouds_.end()) {
      DisplayCloud cloud = std::move(it->second);
      overlayClouds_.erase(it);
      timers_.cancel(TimerKind::LoadDebounce);
      debounceFile_ = 0;
      showCloud(std::move(cloud), camera, true);
      startStatCheck(target, false);
      return;
    }
  }
  // Ready on the GPU side: shown at once, no debounce (SPEC 8.3).
  if (showFromCache(target, camera)) return;
  // Already being prefetched (or loaded for overlay mode): that load becomes
  // the request, debounced or not.
  if (LoadJob* job = liveJobFor(target); job != nullptr && job->role != LoadJob::Role::Request) {
    job->role = LoadJob::Role::Request;
    job->rank = -1;
    job->camera = camera;
  }

  requested_ = target;
  showProgress_ = false;
  timers_.schedule(TimerKind::LoadProgress, t + kLoadProgressDelaySeconds);
  if (leadingEdge) {
    timers_.cancel(TimerKind::LoadDebounce);
    debounceFile_ = 0;
    requestLoad(target, camera, false);
  } else {
    // A load for another file that is not a neighbour was cancelled above;
    // one that is keeps going as a prefetch.
    debounceFile_ = target;
    debounceCamera_ = camera;
    timers_.schedule(TimerKind::LoadDebounce, t + kSwitchDebounceSeconds);
  }
}

bool Engine::Impl::boundsVisibleInFrustum(const Bounds3d& b) const noexcept {
  if (b.empty() || !viewport_.valid()) return true;
  if (camera_.eyeWorld.x >= b.min.x && camera_.eyeWorld.x <= b.max.x &&
      camera_.eyeWorld.y >= b.min.y && camera_.eyeWorld.y <= b.max.y &&
      camera_.eyeWorld.z >= b.min.z && camera_.eyeWorld.z <= b.max.z) {
    return true;
  }
  const double xs[2] = {b.min.x, b.max.x};
  const double ys[2] = {b.min.y, b.max.y};
  const double zs[2] = {b.min.z, b.max.z};
  bool anyInFront = false;
  double minX = std::numeric_limits<double>::infinity();
  double maxX = -std::numeric_limits<double>::infinity();
  double minY = std::numeric_limits<double>::infinity();
  double maxY = -std::numeric_limits<double>::infinity();
  const auto consider = [&](Vec3d p) {
    const ScreenPoint s = camera::project(camera_, viewport_, p);
    if (!s.inFront) return;
    anyInFront = true;
    minX = std::min(minX, s.x);
    maxX = std::max(maxX, s.x);
    minY = std::min(minY, s.y);
    maxY = std::max(maxY, s.y);
  };
  consider(b.center());
  for (int ix = 0; ix < 2; ++ix) {
    for (int iy = 0; iy < 2; ++iy) {
      for (int iz = 0; iz < 2; ++iz) {
        consider(Vec3d{xs[ix], ys[iy], zs[iz]});
      }
    }
  }
  if (!anyInFront) return false;
  return maxX >= 0.0 && minX <= static_cast<double>(viewport_.widthPx) &&
         maxY >= 0.0 && minY <= static_cast<double>(viewport_.heightPx);
}

// ---- Rows ---------------------------------------------------------------------------

std::vector<FileRow> Engine::Impl::fileRows() const {
  std::vector<FileRow> rows;
  const std::vector<FileId> order = rowOrder();  // overlay mode: pinned rows first
  rows.reserve(order.size());
  for (FileId id : order) {
    const workspace::FileEntry* e = workspace_.find(id);
    if (e == nullptr) continue;
    FileRow row;
    row.id = id;
    row.groupId = e->groupId;
    row.groupName = e->groupName;
    row.name = e->name;
    row.fullPath = workspace_.absolutePath(*e).string();
    row.subfolder = e->subfolder;
    row.pointCount = e->header ? e->header->pointCount() : 0;
    row.fileBytes = e->fileBytes;
    row.matches = e->matches;
    row.state = rowState(*e, row.error);
    if (row.state == RowState::Failed) row.errorDetail = failureDetail(*e);
    row.format = fileFormatOf(*e);
    if (e->header && e->header->las) {
      row.versionMajor = e->header->las->versionMajor;
      row.versionMinor = e->header->las->versionMinor;
    }
    row.visible = isVisible(id);  // single mode has no display toggles
    row.color = color::cloudColor(id, canvasTheme_);
    row.pinned = pinned(id);
    row.precisionWarning = e->precisionWarning;
    rows.push_back(std::move(row));
  }
  return rows;
}

RowState Engine::Impl::rowState(const workspace::FileEntry& e, FileError& error) const {
  error = FileError::None;
  // Only the file the user asked for spins; prefetches load quietly (SPEC 9.4).
  // In overlay mode so does a visible cloud being loaded (SPEC 8.8).
  if (e.id == requested_) return RowState::Loading;
  const bool visibleLoad = isVisible(e.id) && std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& job) {
                             return !job->cancelled && job->file == e.id && job->role == LoadJob::Role::Visible;
                           });
  if (visibleLoad) return RowState::Loading;
  if (e.loadFailed) {
    error = toFileError(e.loadError);
    return RowState::Failed;
  }
  if (e.meta == workspace::MetaState::Failed) {
    error = toFileError(e.metaError);
    return RowState::Failed;
  }
  if (readyOnScreen(e.id) || cache_.contains(e.id)) return RowState::Ready;
  // Visible and waiting for its turn to load.
  if (isVisible(e.id) && e.id != selected_) return RowState::Loading;
  return RowState::Unloaded;
}

uint64_t Engine::Impl::rowsRevision() const noexcept {
  // The entries' content has its own revision; the states are folded into a
  // digest, so whatever changes a row (and only that) moves the revision.
  uint64_t key = 0xcbf29ce484222325ull ^ workspace_.revision();
  key ^= static_cast<uint64_t>(canvasTheme_) * 0x517cc1b727220a95ull;
  auto mix = [&key](uint64_t v) {
    key ^= v + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
  };
  for (FileId id : rowOrder()) {
    const workspace::FileEntry* e = workspace_.find(id);
    if (e == nullptr) continue;
    FileError error = FileError::None;
    const RowState state = rowState(*e, error);
    mix(id * 64 + static_cast<uint64_t>(state) * 16 + static_cast<uint64_t>(error));
    mix((isVisible(id) ? 1u : 0u) | (pinned(id) ? 2u : 0u));
  }
  if (key != rowsKey_) {
    rowsKey_ = key;
    ++rowsRevision_;
  }
  return rowsRevision_;
}

}  // namespace pointloom
