// Engine: overlay mode (SPEC 8.8, ADR-016).
//
// The active cloud is displayed_ once it is ready; every other ready visible
// cloud is in overlayClouds_. Visible clouds are never evicted: the cache only
// holds clouds that are not visible. The visible clouds that are not active
// load in the decode slot single mode gives to prefetching, one at a time in
// row order; their results are checked against the workspace, the file
// revision and "still visible", not against viewRequestId, and they never
// move the camera. Next to other visible clouds a file loads in full or not
// at all: no subsets.

#include <algorithm>
#include <cmath>
#include <limits>

#include "facade/EngineImpl.hpp"
#include "pointloom/render/ColorTables.hpp"

namespace pointloom {
namespace {

constexpr size_t kLegendCloudLines = 12;  // SPEC 8.8: at most 12 lines, "+ N more" the last

uint64_t saturatingSub(uint64_t a, uint64_t b) noexcept { return a > b ? a - b : 0; }

/// What a full decode of the file leaves allocated (its display buffers).
uint64_t displayBytes(const io::CloudHeader& header) {
  const io::DecodePlan plan = io::planDecode(header);
  return plan.capacity * plan.displayBytesPerPoint();
}

}  // namespace

// ---- Rows -------------------------------------------------------------------------------------

int64_t Engine::Impl::rowRank(FileId file) const noexcept {
  const int nav = workspace_.navigationIndex(file);
  if (nav >= 0) return static_cast<int64_t>(workspace_.fileCount()) + nav;
  // Not matching the search: a pinned row, listed first in natural order.
  const int index = workspace_.fileIndex(file);
  return index < 0 ? std::numeric_limits<int64_t>::max() : index;
}

bool Engine::Impl::pinned(FileId file) const noexcept {
  return isVisible(file) && workspace_.navigationIndex(file) < 0 && workspace_.find(file) != nullptr;
}

std::vector<FileId> Engine::Impl::visibleInRowOrder() const {
  std::vector<FileId> files;
  if (!overlay()) return files;
  for (FileId file : visible_) {
    if (workspace_.find(file) != nullptr) files.push_back(file);
  }
  std::sort(files.begin(), files.end(), [&](FileId a, FileId b) { return rowRank(a) < rowRank(b); });
  return files;
}

std::vector<FileId> Engine::Impl::rowOrder() const {
  std::vector<FileId> rows;
  for (FileId file : visibleInRowOrder()) {
    if (pinned(file)) rows.push_back(file);
  }
  const std::vector<FileId>& navigation = workspace_.navigation();
  rows.insert(rows.end(), navigation.begin(), navigation.end());
  return rows;
}

// ---- Switching modes --------------------------------------------------------------------------

void Engine::Impl::toggleOverlayMode() {
  if (overlay()) {
    leaveOverlayMode();
  } else {
    enterOverlayMode();
  }
  // The view stays (SPEC 8.8); the screen and the rows change.
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::enterOverlayMode() {
  mode_ = DisplayMode::Overlay;
  // Overlay mode does not prefetch (SPEC 8.4).
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Prefetch) cancelJob(*job);
  }
  sweepJobs();
  prefetchSkipped_.clear();
  visible_.clear();
  if (selected_ != 0 && workspace_.find(selected_) != nullptr) visible_.insert(selected_);

  // The toggles of the last overlay session come back, as many as fit, in row order.
  std::vector<FileId> restore;
  for (FileId file : overlayVisible_) {
    if (file != selected_ && workspace_.find(file) != nullptr) restore.push_back(file);
  }
  std::sort(restore.begin(), restore.end(), [&](FileId a, FileId b) { return rowRank(a) < rowRank(b); });
  // Single mode's dimmed old cloud stays drawn only when it is visible again.
  const FileId old = displayed_ && displayed_->file != selected_ ? displayed_->file : 0;
  if (old != 0 && std::find(restore.begin(), restore.end(), old) != restore.end()) {
    visible_.insert(old);
    restore.erase(std::find(restore.begin(), restore.end(), old));
  }
  if (displayed_ && displayed_->file != selected_) parkDisplayed();

  size_t hidden = 0;
  for (FileId file : restore) {
    if (!fitsAlongsideVisible(file)) {
      ++hidden;
      continue;
    }
    visible_.insert(file);
    adoptVisibleFromCache(file);
  }
  if (hidden > 0) raiseToast(ToastKind::CloudsHidden);
  workspace_.touch();
  jobEnded();  // loads the visible clouds that are not ready
}

void Engine::Impl::leaveOverlayMode() {
  overlayVisible_ = visible_;
  mode_ = DisplayMode::Single;
  visible_.clear();
  retryVisible_.clear();
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Visible) cancelJob(*job);
  }
  sweepJobs();
  releaseOverlayClouds(/*keepInCache=*/true);  // only the active cloud stays on screen
  workspace_.touch();
  jobEnded();  // prefetches around the active cloud
}

// ---- Toggles and the active cloud ----------------------------------------------------------------

void Engine::Impl::setVisible(FileId id, bool visible) {
  if (!overlay() || workspace_.find(id) == nullptr) return;
  if (!visible) {
    hideCloud(id);
    jobEnded();
    return;
  }
  if (visible_.count(id) != 0) return;
  if (visible_.empty()) {
    // Nothing on screen: the cloud turned on becomes the active one (SPEC 8.8).
    navigate(id, SwitchCamera::KeepView, /*debounce=*/false);
    return;
  }
  if (!fitsAlongsideVisible(id)) {
    raiseToast(ToastKind::NotEnoughMemory);
    return;
  }
  visible_.insert(id);
  if (!adoptVisibleFromCache(id)) {
    // Failed before: read once more, the file may have changed (SPEC 8.3).
    const workspace::FileEntry* e = workspace_.find(id);
    if (e->loadFailed || e->meta == workspace::MetaState::Failed) retryVisible_.insert(id);
  }
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  jobEnded();
}

void Engine::Impl::hideCloud(FileId file) {
  if (!isVisible(file)) return;
  const std::vector<FileId> order = rowOrder();  // taken first: a pinned row leaves with its toggle
  visible_.erase(file);
  retryVisible_.erase(file);
  if (LoadJob* job = liveJobFor(file); job != nullptr && job->role == LoadJob::Role::Visible) cancelJob(*job);
  sweepJobs();
  releaseOverlayCloud(file, /*keepInCache=*/true);
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  if (file != selected_) return;

  if (const FileId next = nearestVisible(order, file); next != 0) {
    navigate(next, SwitchCamera::KeepView, /*debounce=*/false);
    return;
  }
  // No visible cloud left: the viewport is empty (SPEC 8.8).
  ++viewRequestId_;
  abandonPick();
  pickingPivot_ = false;
  dropLoadRequests();
  requested_ = 0;
  selected_ = 0;
  failedFile_ = 0;
  failure_ = FileError::None;
  failureBytes_ = 0;
  cancelledStatus_ = false;
  stashDisplayed(0);
}

FileId Engine::Impl::nearestVisible(const std::vector<FileId>& order, FileId from) const noexcept {
  // The active cloud passes to the nearest other visible one in row order; a
  // tie goes down the list (SPEC 8.8).
  const auto it = std::find(order.begin(), order.end(), from);
  if (it == order.end()) return 0;
  const auto at = it - order.begin();
  const auto n = static_cast<ptrdiff_t>(order.size());
  for (ptrdiff_t d = 1; d < n; ++d) {
    for (const ptrdiff_t i : {at + d, at - d}) {
      if (i >= 0 && i < n && order[static_cast<size_t>(i)] != from && isVisible(order[static_cast<size_t>(i)])) {
        return order[static_cast<size_t>(i)];
      }
    }
  }
  return 0;
}

void Engine::Impl::refuseVisible(FileId file) {
  raiseToast(ToastKind::NotEnoughMemory);
  hideCloud(file);
}

void Engine::Impl::overlayStep(int direction, SwitchCamera camera) {
  const std::vector<FileId> order = visibleInRowOrder();
  const auto it = std::find(order.begin(), order.end(), selected_);
  if (it == order.end()) return;
  const ptrdiff_t to = (it - order.begin()) + direction;
  if (to < 0 || to >= static_cast<ptrdiff_t>(order.size())) return;  // the ends stop, no wrap
  navigate(order[static_cast<size_t>(to)], camera);
}

// ---- Memory ------------------------------------------------------------------------------------

bool Engine::Impl::othersVisible(FileId file) const noexcept {
  return overlay() && visible_.size() > (visible_.count(file) != 0 ? 1u : 0u);
}

uint64_t Engine::Impl::queuedVisibleBytes(FileId except) const {
  uint64_t bytes = 0;
  for (FileId file : visible_) {
    if (file == except || readyOnScreen(file)) continue;
    // A decode that started holds its memory already.
    const bool started = std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& job) {
      return !job->cancelled && job->file == file &&
             (job->running() || job->phase == LoadJob::Phase::Publishing);
    });
    if (started) continue;
    const workspace::FileEntry* e = workspace_.find(file);
    if (e != nullptr && e->header && e->meta == workspace::MetaState::Ready && !e->loadFailed) {
      bytes += displayBytes(*e->header);
    }
  }
  return bytes;
}

bool Engine::Impl::fitsAlongsideVisible(FileId file) const {
  const workspace::FileEntry* e = workspace_.find(file);
  if (e == nullptr) return false;
  uint64_t need = 0;
  if (const loading::CloudCache::Entry* cached = cache_.find(file)) {
    need = cached->bytes;  // in memory already; it only stops being evictable
  } else if (e->header && e->meta == workspace::MetaState::Ready && !e->loadFailed) {
    need = io::estimateDecodePeakBytes(*e->header, io::planDecode(*e->header));
  } else {
    return true;  // not known yet: decided when its load starts (SPEC 8.8)
  }
  // What stays and cannot be evicted: the screen, the visible clouds and the loads.
  const uint64_t stable = saturatingSub(ledger_.committedBytes(), transientBytes());
  const uint64_t kept = saturatingSub(stable, cache_.bytes());
  return kept + queuedVisibleBytes(file) + need <= ledger_.budget();
}

// ---- Clouds on screen ----------------------------------------------------------------------------

bool Engine::Impl::readyOnScreen(FileId file) const noexcept {
  return (displayed_ && displayed_->file == file) || overlayClouds_.count(file) != 0;
}

void Engine::Impl::parkDisplayed() { stashDisplayed(0); }

bool Engine::Impl::adoptVisibleFromCache(FileId file) {
  if (file == selected_ || !cache_.contains(file)) return false;
  std::optional<DisplayCloud> cloud = cache_.take(file);
  if (!cloud) return false;
  overlayClouds_.insert_or_assign(file, std::move(*cloud));
  startStatCheck(file, false);  // turned on: checked on disk (SPEC 8.3)
  markUiChanged();
  requestRedraw();
  return true;
}

void Engine::Impl::releaseOverlayCloud(FileId file, bool keepInCache) noexcept {
  const auto it = overlayClouds_.find(file);
  if (it == overlayClouds_.end()) return;
  DisplayCloud cloud = std::move(it->second);
  overlayClouds_.erase(it);
  try {
    if (keepInCache && cacheable(cloud)) {
      cacheCloud(std::move(cloud), true);
    } else {
      releaseCloud(cloud);
    }
  } catch (...) {
    releaseCloud(cloud);
  }
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::releaseOverlayClouds(bool keepInCache) noexcept {
  std::vector<FileId> files;
  try {
    for (const auto& [file, cloud] : overlayClouds_) files.push_back(file);
  } catch (...) {
    for (auto& [file, cloud] : overlayClouds_) releaseCloud(cloud);
    overlayClouds_.clear();
    return;
  }
  for (FileId file : files) releaseOverlayCloud(file, keepInCache);
}

// ---- Loading the visible clouds ------------------------------------------------------------------

LoadJob* Engine::Impl::visibleJob() noexcept {
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Visible) return job.get();
  }
  return nullptr;
}

void Engine::Impl::scheduleVisibleLoads() {
  if (!overlay() || shutDown_ || visibleJob() != nullptr) return;
  for (FileId file : visibleInRowOrder()) {
    // The active cloud loads as the request; a refused toggle may be off by now.
    if (file == selected_ || !isVisible(file) || readyOnScreen(file)) continue;
    if (adoptVisibleFromCache(file)) continue;
    const bool busy = std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& j) { return j->file == file; });
    if (busy) continue;  // a cancelled job of it is still running
    const workspace::FileEntry* entry = workspace_.find(file);
    const bool failed = entry->loadFailed || entry->meta == workspace::MetaState::Failed;
    if (failed && retryVisible_.erase(file) == 0) continue;
    if (startJob(file, LoadJob::Role::Visible, -1, SwitchCamera::KeepView, false) != nullptr) return;
  }
}

// ---- Camera ------------------------------------------------------------------------------------

bool Engine::Impl::fitVisible() {
  const std::vector<const DisplayCloud*> drawn = drawnClouds();
  if (drawn.empty()) return false;
  Bounds3d all;
  for (const DisplayCloud* c : drawn) all.merge(c->stats.robustBounds);
  settleCamera();
  // ⇧F: the union of the visible clouds; the pivot is its centre (ADR-003).
  if (!camera::fitBounds(camera_, viewport_, all, PivotSource::VisibleCenter)) {
    raiseToast(ToastKind::NoPoints);
    return false;
  }
  showPivotMarker();
  markUiChanged();
  requestRedraw();
  return true;
}

const DisplayCloud* Engine::Impl::nearestDrawnToViewLine() const noexcept {
  const Vec3d eye = camera_.eyeWorld;
  const Vec3d forward = camera::forward(camera_);
  const DisplayCloud* best = nullptr;
  double bestDistance = std::numeric_limits<double>::infinity();
  auto consider = [&](const DisplayCloud& cloud) {
    if (cloud.pointCount == 0 || cloud.stats.robustBounds.empty()) return;
    const Vec3d c = cloud.stats.robustBounds.center();
    if (!camera::isInFrustum(camera_, viewport_, c)) return;
    const Vec3d v = c - eye;
    const double d = length(v - forward * dot(v, forward));
    if (d < bestDistance) {
      bestDistance = d;
      best = &cloud;
    }
  };
  if (displayed_) consider(*displayed_);
  for (const auto& [file, cloud] : overlayClouds_) consider(cloud);
  return best;
}

// ---- Legend --------------------------------------------------------------------------------------

void Engine::Impl::fillCloudLegend(LegendInfo& legend) const {
  const std::vector<FileId> order = visibleInRowOrder();
  std::vector<FileId> lines = order;
  if (order.size() > kLegendCloudLines) {
    // The last line says "+ N more"; the active cloud is always listed.
    lines.assign(order.begin(), order.begin() + (kLegendCloudLines - 1));
    if (std::find(lines.begin(), lines.end(), selected_) == lines.end() &&
        std::find(order.begin(), order.end(), selected_) != order.end()) {
      lines.back() = selected_;
    }
    legend.moreClouds = static_cast<uint32_t>(order.size() - lines.size());
  }
  for (FileId file : lines) {
    const workspace::FileEntry* e = workspace_.find(file);
    if (!e) continue;
    FileError error = FileError::None;
    rowState(*e, error);
    legend.clouds.push_back(LegendCloud{file, e->name, color::cloudColor(file), file == selected_, error});
  }
}

}  // namespace pointloom
