// Engine: loading, the cache and the memory budget (SPEC 8.3 / 8.4).
//
// Jobs. At most one request (the file the user asked for) and one prefetch
// are live at a time, on the two decode threads. A cancelled job stays until
// its worker returns and keeps counting its memory until then. Every job goes
//   [header] -> waiting for memory -> decoding -> [shrinking] -> publishing -> ready
// and ends on screen, in the cache, or failed / cancelled / stale.
//
// Memory. A decode reserves its estimated peak before it starts. Whether it
// loads in full, which cached clouds make room and how large a subset gets is
// decided against the memory that stays: released allocations the GPU still
// holds and cancelled jobs are on their way out and do not count against the
// decision, but the decode only starts once that memory is actually gone, so
// committed memory never exceeds the budget.
//
// Prefetch. Once the selected file is on screen, its neighbours in the
// navigation list are loaded one at a time in the order +1, -1, +2, -2 (+ is
// the direction of the last move). A prefetch is never a subset and never
// pushes out a cached cloud more likely to be needed than itself; if it does
// not fit, it is skipped.

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

#include "facade/EngineImpl.hpp"

namespace pointloom {
namespace {

constexpr int kPrefetchReach = 2;                  // SPEC 8.4: two files before and after
constexpr uint64_t kShrinkWasteDenominator = 4;    // shrink when more than 1/4 of the slots are empty

uint64_t saturatingSub(uint64_t a, uint64_t b) noexcept { return a > b ? a - b : 0; }

}  // namespace

// ---- Jobs -----------------------------------------------------------------------------

LoadJob* Engine::Impl::findJob(uint64_t id) noexcept {
  for (auto& job : jobs_) {
    if (job->id == id) return job.get();
  }
  return nullptr;
}

LoadJob* Engine::Impl::liveJobFor(FileId file) noexcept {
  for (auto& job : jobs_) {
    if (!job->cancelled && job->file == file && job->epoch == workspaceEpoch_) return job.get();
  }
  return nullptr;
}

LoadJob* Engine::Impl::requestJob() noexcept {
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Request && job->file != 0) return job.get();
  }
  return nullptr;
}

LoadJob* Engine::Impl::prefetchJob() noexcept {
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Prefetch) return job.get();
  }
  return nullptr;
}

bool Engine::Impl::loadInFlight() const noexcept {
  return std::any_of(jobs_.begin(), jobs_.end(), [](const auto& job) { return !job->cancelled; });
}

LoadState Engine::Impl::loadStateOf(FileId file) const {
  for (const auto& job : jobs_) {
    if (job->cancelled || job->file != file || job->epoch != workspaceEpoch_) continue;
    switch (job->phase) {
      case LoadJob::Phase::Header:
      case LoadJob::Phase::WaitingForMemory: return LoadState::MetadataReady;
      case LoadJob::Phase::Decoding:
      case LoadJob::Phase::Shrinking: return LoadState::Decoding;
      case LoadJob::Phase::Publishing: return LoadState::Publishing;
    }
  }
  if ((displayed_ && displayed_->file == file) || cache_.contains(file)) return LoadState::Ready;
  const workspace::FileEntry* entry = workspace_.find(file);
  if (entry == nullptr) return LoadState::Discovered;
  if (entry->loadFailed || entry->meta == workspace::MetaState::Failed) return LoadState::Failed;
  if (auto it = outcomes_.find(file); it != outcomes_.end()) return it->second;
  return entry->meta == workspace::MetaState::Ready ? LoadState::MetadataReady : LoadState::Discovered;
}

uint64_t Engine::Impl::jobBytes(const LoadJob& job) const noexcept {
  uint64_t bytes = ledger_.reservationOf(job.id) + ledger_.chargeOf(job.id);
  for (AllocationId id : {job.buffers.positions, job.buffers.intensity, job.buffers.rgba, job.buffers.label,
                          job.shrunk.positions, job.shrunk.intensity, job.shrunk.rgba, job.shrunk.label}) {
    if (id != 0 && ledger_.isLive(id)) bytes += ledger_.bytesOf(id);
  }
  return bytes;
}

uint64_t Engine::Impl::transientBytes() const noexcept {
  uint64_t bytes = ledger_.releasingBytes();
  // A decode can wait for the temporary LZF buffers instead of loading a subset.
  if (compressedReadId_) bytes += ledger_.reservationOf(compressedReadId_);
  for (const auto& job : jobs_) {
    if (job->cancelled) bytes += jobBytes(*job);
  }
  return bytes;
}

uint64_t Engine::Impl::cloudBytes(const DisplayCloud& cloud) const noexcept {
  uint64_t bytes = ledger_.chargeOf(cloud.key);
  for (AllocationId id : cloud.allocations()) bytes += ledger_.bytesOf(id);
  return bytes;
}

void Engine::Impl::cancelJob(LoadJob& job) noexcept {
  if (job.cancelled) return;
  job.cancelled = true;
  if (job.cancel) job.cancel->store(true, std::memory_order_relaxed);
  if (job.file != 0) {
    try {
      outcomes_[job.file] = LoadState::Cancelled;
    } catch (...) {
    }
  }
}

void Engine::Impl::sweepJobs() noexcept {
  for (size_t i = 0; i < jobs_.size();) {
    const LoadJob& job = *jobs_[i];
    // Header reads hold no memory and their result finds no job; a job that
    // waits or publishes has no worker at all.
    if (job.cancelled && !job.running()) {
      retireJob(job.id);
    } else {
      ++i;
    }
  }
}

void Engine::Impl::retireJob(uint64_t id) noexcept {
  for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
    LoadJob& job = **it;
    if (job.id != id) continue;
    releaseBuffers(job.buffers);
    releaseBuffers(job.shrunk);
    ledger_.discharge(job.id);
    ledger_.unreserve(job.id);
    jobs_.erase(it);
    markUiChanged();
    return;
  }
}

void Engine::Impl::jobEnded() {
  sweepJobs();
  tryStartWaiting();
  schedulePrefetch();
}

// ---- Requests ---------------------------------------------------------------------------

void Engine::Impl::requestLoad(FileId file, SwitchCamera camera, bool reload) {
  if (file == 0 || workspace_.find(file) == nullptr) return;
  if (!reload && showFromCache(file, camera)) return;
  if (LoadJob* existing = liveJobFor(file)) {
    if (!reload) {
      if (existing->role != LoadJob::Role::Request) {
        // The prefetch (or overlay load) of this file becomes the request.
        existing->role = LoadJob::Role::Request;
        existing->rank = -1;
        existing->camera = camera;
      } else {
        existing->camera = mergeSwitchCamera(existing->camera, camera);  // already loading this file
      }
      return;
    }
    cancelJob(*existing);  // reloading: start over
  }
  // Prefetches that have not started give way to the request.
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Prefetch &&
        (job->phase == LoadJob::Phase::Header || job->phase == LoadJob::Phase::WaitingForMemory)) {
      cancelJob(*job);
    }
  }
  sweepJobs();
  startJob(file, LoadJob::Role::Request, -1, camera, reload);
}

LoadJob* Engine::Impl::startJob(FileId file, LoadJob::Role role, int rank, SwitchCamera camera, bool reload) {
  workspace::FileEntry* entry = workspace_.find(file);
  if (entry == nullptr) return nullptr;
  auto owned = std::make_unique<LoadJob>();
  LoadJob& job = *owned;
  job.id = nextJobId_++;
  job.file = file;
  job.epoch = workspaceEpoch_;
  job.role = role;
  job.rank = rank;
  job.camera = camera;
  job.cancel = std::make_shared<std::atomic<bool>>(false);
  job.progress = std::make_shared<std::atomic<uint64_t>>(0);
  jobs_.push_back(std::move(owned));
  outcomes_.erase(file);
  markUiChanged();
  const uint64_t id = job.id;
  // The header from the scan is enough unless the file is being reloaded,
  // failed before, or has not been read yet: then stat + read it first. A
  // prefetch only uses scanned headers.
  if (!reload && !entry->loadFailed && entry->meta == workspace::MetaState::Ready && entry->header) {
    job.header = entry->header;
    if (admit(job)) tryStartWaiting();
  } else if (role == LoadJob::Role::Prefetch) {
    retireJob(id);
  } else {
    startHeaderPhase(job);
  }
  return findJob(id);
}

void Engine::Impl::startHeaderPhase(LoadJob& job) {
  const workspace::FileEntry* entry = workspace_.find(job.file);
  if (entry == nullptr) {
    retireJob(job.id);
    return;
  }
  const std::filesystem::path path = workspace_.absolutePath(*entry);
  const uint64_t jobId = job.id;
  const FileId file = job.file;
  job.phase = LoadJob::Phase::Header;
  const bool submitted = io_->submit([this, jobId, file, path] {
    LoadHeaderRead ev;
    ev.jobId = jobId;
    ev.result = workspace::readHeaderFor(file, path);
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (!submitted) retireJob(jobId);
}

bool Engine::Impl::admit(LoadJob& job) {
  const uint64_t id = job.id;
  const io::CloudHeader& header = *job.header;
  const io::DecodePlan full = io::planDecode(header);
  const uint64_t fullPeak = io::estimateDecodePeakBytes(header, full);
  const uint64_t budget = ledger_.budget();
  // Memory that stays: what is already on its way out does not count (see the top).
  auto stable = [&] { return saturatingSub(ledger_.committedBytes(), transientBytes()); };
  auto shortfall = [&](uint64_t peak) { return saturatingSub(stable() + peak, budget); };

  if (job.role == LoadJob::Role::Prefetch) {
    // Never a subset, never at the cost of a cloud more likely to be needed.
    const loading::EvictionPlan plan =
        loading::planEviction(evictionCandidates(selected_), shortfall(fullPeak), job.rank);
    if (!plan.enough) {
      prefetchSkipped_.insert(job.file);
      retireJob(id);
      return false;
    }
    for (FileId victim : plan.victims) evictCached(victim);
    job.plan = full;
    job.peakBytes = fullPeak;
  } else {
    loading::EvictionPlan plan = loading::planEviction(evictionCandidates(selected_), shortfall(fullPeak), -1);
    if (!plan.enough) {
      // Prefetches give way before the request is cut down to a subset.
      for (auto& other : jobs_) {
        if (other->id != id && !other->cancelled && other->role == LoadJob::Role::Prefetch) cancelJob(*other);
      }
      sweepJobs();
      plan = loading::planEviction(evictionCandidates(selected_), shortfall(fullPeak), -1);
    }
    if (!plan.enough && othersVisible(job.file)) {
      // Next to other visible clouds a file loads in full or not at all (SPEC 8.8).
      const FileId file = job.file;
      retireJob(id);
      refuseVisible(file);
      return false;
    }
    for (FileId victim : plan.victims) evictCached(victim);
    if (plan.enough) {
      job.plan = full;
      job.peakBytes = fullPeak;
    } else {
      // A subset (SPEC 8.1): as many whole blocks as the memory that stays allows.
      const uint64_t available = saturatingSub(budget, stable());
      const uint64_t fixed = io::estimateDecodePeakBytes(header, io::planDecode(header, 0));
      uint64_t lo = 0;
      uint64_t hi = full.blockCount;
      while (lo < hi) {
        const uint64_t mid = lo + (hi - lo + 1) / 2;
        const io::DecodePlan p = io::planDecode(header, mid * IndexMap::kBlockSize);
        if (io::estimateDecodePeakBytes(header, p) <= available) {
          lo = mid;
        } else {
          hi = mid - 1;
        }
      }
      if (lo == 0) {
        // Not even one block: binary_compressed data that cannot be
        // decompressed within the budget, or no memory left at all.
        const FileId file = job.file;
        retireJob(id);
        failRequest(file, FileError::ExceedsMemoryBudget, fixed);
        return false;
      }
      job.plan = io::planDecode(header, lo * IndexMap::kBlockSize);
      job.peakBytes = io::estimateDecodePeakBytes(header, job.plan);
    }
  }
  job.phase = LoadJob::Phase::WaitingForMemory;
  return true;
}

void Engine::Impl::setMemoryBudget(uint64_t bytes) {
  if (bytes == ledger_.budget()) return;
  ledger_.setBudget(bytes);
  // A waiting plan might no longer fit even after all transient buffers
  // are released. Recompute it now so it can load a subset or report failure.
  auto reconsider = [this](LoadJob* job) {
    if (job && job->phase == LoadJob::Phase::WaitingForMemory) admit(*job);
  };
  reconsider(requestJob());
  reconsider(visibleJob());
  reconsider(prefetchJob());
  tryStartWaiting();
}

void Engine::Impl::tryStartWaiting() {
  for (const LoadJob::Role role : {LoadJob::Role::Request, LoadJob::Role::Prefetch, LoadJob::Role::Visible}) {
    std::vector<uint64_t> waiting;
    for (const auto& job : jobs_) {
      if (job->cancelled || job->role != role || job->phase != LoadJob::Phase::WaitingForMemory) continue;
      waiting.push_back(job->id);
    }
    for (uint64_t id : waiting) {
      LoadJob* job = findJob(id);
      if (!job || job->cancelled || job->phase != LoadJob::Phase::WaitingForMemory) continue;
      auto fits = [&] { return job->peakBytes <= saturatingSub(ledger_.budget(), ledger_.committedBytes()); };
      if (!fits()) {
        // A higher-priority request may have become resident while this job
        // waited for a pick. Once no more memory is due back, its old plan
        // can never start. Recompute it or report the refusal now.
        if (transientBytes() || std::any_of(jobs_.begin(), jobs_.end(), [](const auto& other) {
              return other->running() || other->phase == LoadJob::Phase::Publishing;
            })) return;
        if (!admit(*job)) {
          // GPU releases and point reads can wake the queue without a
          // jobEnded() call. A refused layer must still free its slot.
          if (role == LoadJob::Role::Visible) scheduleVisibleLoads();
          continue;
        }
        if (!fits()) return;  // wait for the evicted buffers to be released
      }
      startDecode(*job);
    }
  }
}

void Engine::Impl::startDecode(LoadJob& job) {
  const workspace::FileEntry* entry = workspace_.find(job.file);
  const uint64_t id = job.id;
  if (entry == nullptr || !job.header) {
    retireJob(id);
    return;
  }
  try {
    job.buffers = allocateBuffers(job.plan.capacity, job.plan.intensity, job.plan.rgba, job.plan.label);
  } catch (const std::bad_alloc&) {
    const FileId file = job.file;
    retireJob(id);
    failRequest(file, FileError::OutOfMemory);
    return;
  }
  uint64_t outputBytes = 0;
  for (AllocationId a : job.buffers.ids()) outputBytes += ledger_.bytesOf(a);
  ledger_.reserve(id, saturatingSub(job.peakBytes, outputBytes));
  job.phase = LoadJob::Phase::Decoding;

  io::DecodeTarget target;
  target.capacity = job.plan.capacity;
  target.positions = job.buffers.positionsPtr;
  target.intensity = job.buffers.intensityPtr;
  target.rgba = job.buffers.rgbaPtr;
  target.label = job.buffers.labelPtr;
  const std::filesystem::path path = workspace_.absolutePath(*entry);
  const std::shared_ptr<const io::CloudHeader> header = job.header;
  const std::shared_ptr<std::atomic<bool>> cancel = job.cancel;
  const std::shared_ptr<std::atomic<uint64_t>> progress = job.progress;
  const uint64_t maxLoaded = job.plan.subset ? job.plan.capacity : std::numeric_limits<uint64_t>::max();
  const Clock* clock = clock_;
  const bool submitted = decode_->submit([this, id, path, header, target, cancel, progress, maxLoaded, clock] {
    LoadFinished ev;
    ev.jobId = id;
    io::DecodeOptions options;
    options.clock = clock;
    options.maxLoadedPoints = maxLoaded;
    options.progress = progress.get();
    ev.result = io::decodeCloud(path, *header, target, options, cancel.get());
    // Worker threads never touch engine state; they only enqueue (ADR-013).
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (!submitted) retireJob(id);
}

void Engine::Impl::handleEvent(LoadHeaderRead& e) {
  LoadJob* job = findJob(e.jobId);
  if (job == nullptr || job->phase != LoadJob::Phase::Header) return;
  const uint64_t id = job->id;
  const FileId file = job->file;
  workspace::FileEntry* entry = workspace_.find(file);
  if (job->cancelled || job->epoch != workspaceEpoch_ || entry == nullptr) {
    retireJob(id);
    jobEnded();
    return;
  }
  workspace::HeaderReadResult& r = e.result;
  // A file whose decode failed is retried only once it changed (SPEC 8.3).
  if (entry->loadFailed && r.revision == entry->loadFailedRevision) {
    retireJob(id);
    failRequest(file, toFileError(entry->loadError));
    jobEnded();
    return;
  }
  entry->loadFailed = false;
  entry->metaRevision = r.revision;
  if (!r.error.ok()) {
    entry->meta = workspace::MetaState::Failed;
    entry->metaError = r.error;
    entry->header.reset();
    retireJob(id);
    failRequest(file, toFileError(r.error));
    jobEnded();
    return;
  }
  entry->meta = workspace::MetaState::Ready;
  entry->metaError = {};
  entry->header = r.header;
  workspace_.touch();
  if (markIfUnsupported(*entry)) {  // LAZ: the header is known, the points are not read (SPEC 8.1)
    retireJob(id);
    failRequest(file, toFileError(entry->loadError));
    jobEnded();
    return;
  }
  job->header = std::move(r.header);
  if (admit(*job)) tryStartWaiting();
}

void Engine::Impl::handleEvent(LoadFinished& e) {
  LoadJob* job = findJob(e.jobId);
  if (job == nullptr || job->phase != LoadJob::Phase::Decoding) return;
  const uint64_t id = job->id;
  const FileId file = job->file;
  ledger_.unreserve(id);  // the decode's temporaries are gone
  io::DecodeResult& r = e.result;

  if (job->cancelled || job->epoch != workspaceEpoch_ || r.cancelled()) {
    if (job->epoch == workspaceEpoch_) outcomes_[file] = LoadState::Cancelled;
    retireJob(id);
    workspace_.touch();
    jobEnded();
    return;
  }
  workspace::FileEntry* entry = workspace_.find(file);
  if (entry == nullptr) {
    retireJob(id);
    jobEnded();
    return;
  }
  if (r.stale()) {
    // The file changed while it was read. A request (or a visible cloud's
    // load) reads the header again and retries once; a prefetch just stops.
    entry->meta = workspace::MetaState::Pending;
    entry->header.reset();
    outcomes_[file] = LoadState::Stale;
    const bool wanted = (job->role == LoadJob::Role::Request && file == requested_) ||
                        (job->role == LoadJob::Role::Visible && isVisible(file));
    if (wanted && !job->retriedStale) {
      releaseBuffers(job->buffers);
      job->retriedStale = true;
      job->progress->store(0, std::memory_order_relaxed);
      startHeaderPhase(*job);
      return;
    }
    const bool request = job->role == LoadJob::Role::Request;
    retireJob(id);
    if (request) failRequest(file, FileError::Changed);
    jobEnded();
    return;
  }
  if (!r.ok()) {
    entry->loadFailed = true;
    entry->loadError = r.error;
    entry->loadFailedRevision = job->header ? job->header->revision() : io::FileRevision{};
    retireJob(id);
    failRequest(file, toFileError(r.error));
    workspace_.touch();
    jobEnded();
    return;
  }

  entry->precisionWarning = r.stats.coarseQuantization();
  if (job->header) {  // later refreshes compare against what was decoded
    entry->fileBytes = job->header->revision().size;
    entry->listedMtimeNs = job->header->revision().mtimeNs;
  }
  workspace_.touch();

  DisplayCloud cloud;
  cloud.key = id;
  cloud.file = file;
  cloud.sourceName = entry->name;
  cloud.epoch = job->epoch;
  cloud.positions = job->buffers.positions;
  cloud.intensity = job->buffers.intensity;
  cloud.rgba = job->buffers.rgba;
  cloud.label = job->buffers.label;
  cloud.positionData = job->buffers.positionsPtr;
  cloud.pointCount = r.stats.loadedPointCount;
  cloud.subset = r.plan.subset;
  cloud.wideColor = r.wideColor;
  cloud.stats = r.stats;
  cloud.indexMap = std::move(r.indexMap);
  cloud.revision = job->header ? job->header->revision() : io::FileRevision{};
  if (job->header) {
    cloud.horizontalUnit = job->header->crs.horizontal;
    cloud.verticalUnit = job->header->crs.vertical;
    cloud.geographic = job->header->crs.geographic;
    cloud.format = job->header->format;
  }
  cloud.timings = r.timings;
  ledger_.charge(id, cloud.indexMap.memoryBytes());
  job->cloud = std::move(cloud);
  job->decodedAt = now();

  // Many invalid points (organized clouds, ADR-021): copy the compacted points
  // into right-sized buffers before the GPU sees them, if the budget holds the
  // old and the new buffers at the same time.
  const uint64_t capacity = job->plan.capacity;
  const uint64_t loaded = job->cloud->pointCount;
  if (capacity > 0 && (capacity - loaded) * kShrinkWasteDenominator > capacity) {
    const uint64_t newBytes = loaded * job->plan.displayBytesPerPoint();
    if (ledger_.committedBytes() + newBytes <= ledger_.budget()) {
      if (loaded == 0) {
        releaseBuffers(job->buffers);
        job->cloud->positions = job->cloud->intensity = job->cloud->rgba = job->cloud->label = 0;
        job->cloud->positionData = nullptr;
        beginPublish(*job);
        return;
      }
      try {
        job->shrunk = allocateBuffers(loaded, job->buffers.intensity != 0, job->buffers.rgba != 0,
                                      job->buffers.label != 0);
      } catch (const std::bad_alloc&) {
        beginPublish(*job);
        return;
      }
      job->phase = LoadJob::Phase::Shrinking;
      const CloudBuffers from = job->buffers;
      const CloudBuffers to = job->shrunk;
      const bool submitted = decode_->submit([this, id, from, to, loaded] {
        const auto n = static_cast<size_t>(loaded);
        std::memcpy(to.positionsPtr, from.positionsPtr, n * sizeof(PackedPosition));
        if (to.intensityPtr != nullptr) std::memcpy(to.intensityPtr, from.intensityPtr, n * sizeof(IntensityValue));
        if (to.rgbaPtr != nullptr) std::memcpy(to.rgbaPtr, from.rgbaPtr, n * sizeof(Rgba8));
        if (to.labelPtr != nullptr) std::memcpy(to.labelPtr, from.labelPtr, n * sizeof(LabelValue));
        events_.push(ShrinkFinished{id});
        notifier_.signalPendingWork();
      });
      if (!submitted) {
        releaseBuffers(job->shrunk);
        beginPublish(*job);
      }
      return;
    }
  }
  beginPublish(*job);
}

void Engine::Impl::handleEvent(ShrinkFinished& e) {
  LoadJob* job = findJob(e.jobId);
  if (job == nullptr || job->phase != LoadJob::Phase::Shrinking) return;
  if (job->cancelled || job->epoch != workspaceEpoch_) {
    retireJob(job->id);
    jobEnded();
    return;
  }
  // The GPU never saw the old buffers: they are freed at once.
  releaseBuffers(job->buffers);
  job->buffers = job->shrunk;
  job->shrunk = {};
  DisplayCloud& cloud = *job->cloud;
  cloud.positions = job->buffers.positions;
  cloud.intensity = job->buffers.intensity;
  cloud.rgba = job->buffers.rgba;
  cloud.label = job->buffers.label;
  cloud.positionData = job->buffers.positionsPtr;
  beginPublish(*job);
}

void Engine::Impl::beginPublish(LoadJob& job) {
  job.phase = LoadJob::Phase::Publishing;
  const std::vector<AllocationId> ids = job.cloud->allocations();
  job.unpublished = std::unordered_set<AllocationId>(ids.begin(), ids.end());
  markUiChanged();
  if (job.unpublished.empty()) {
    completePublish(job.id);  // nothing to upload
    return;
  }
  for (AllocationId a : ids) allocator_->publish(a);  // completions arrive as AllocationPublishedEvent
}

void Engine::Impl::completePublish(uint64_t jobId) {
  LoadJob* job = findJob(jobId);
  if (job == nullptr) return;
  if (job->cancelled || job->epoch != workspaceEpoch_ || !job->cloud) {
    retireJob(jobId);
    jobEnded();
    return;
  }
  DisplayCloud cloud = std::move(*job->cloud);
  cloud.publishMs = (now() - job->decodedAt) * 1000.0;
  const LoadJob::Role role = job->role;
  const SwitchCamera camera = job->camera;
  // The cloud owns the buffers and the charge from here on.
  jobs_.erase(std::find_if(jobs_.begin(), jobs_.end(), [&](const auto& j) { return j->id == jobId; }));

  if (cloud.file == 0) {
    if (syntheticLoading_) {
      showCloud(std::move(cloud), SwitchCamera::Policy, false);
    } else {
      releaseCloud(cloud);
    }
  } else if (cloud.file == selected_ && cloud.file == requested_) {
    // The request, or a prefetch of the file the user asked for meanwhile
    // (still within the switch debounce).
    const SwitchCamera cam = role == LoadJob::Role::Request ? camera : debounceCamera_;
    if (debounceFile_ == cloud.file) {
      timers_.cancel(TimerKind::LoadDebounce);
      debounceFile_ = 0;
    }
    showCloud(std::move(cloud), cam, false);
  } else if (isVisible(cloud.file) && cloud.file != selected_) {
    // A visible cloud that is not the active one: drawn at once, the camera stays (SPEC 8.8).
    const FileId addedId = cloud.file;
    const Bounds3d addedBounds = cloud.stats.robustBounds;
    releaseOverlayCloud(cloud.file, false);
    overlayClouds_.insert_or_assign(cloud.file, std::move(cloud));
    if (pendingOutsideViewCheck_.erase(addedId) > 0 && viewport_.valid() && !boundsVisibleInFrustum(addedBounds)) {
      raiseToast(ToastKind::AddedOutsideView);
    }
    requestRedraw();
  } else if (cacheable(cloud)) {
    cacheCloud(std::move(cloud), false);
  } else {
    releaseCloud(cloud);
  }
  markUiChanged();
  jobEnded();
}

// ---- The display and the cache ---------------------------------------------------------------

bool Engine::Impl::cacheable(const DisplayCloud& cloud) const noexcept {
  // Subsets are not kept: selected again, the file loads with the memory free then.
  return cacheEnabled_ && cloud.file != 0 && !cloud.subset && cloud.epoch == workspaceEpoch_ &&
         memoryPressure_ < 2 && workspace_.find(cloud.file) != nullptr;
}

void Engine::Impl::cacheCloud(DisplayCloud cloud, bool shown) {
  evictCached(cloud.file);
  const uint64_t bytes = cloudBytes(cloud);
  cache_.put(std::move(cloud), bytes, now(), shown);
  markUiChanged();
}

void Engine::Impl::evictCached(FileId file) noexcept {
  if (!cache_.contains(file)) return;
  try {
    std::optional<DisplayCloud> cloud = cache_.take(file);
    if (cloud) releaseCloud(*cloud);  // deferred until the GPU is done with it
  } catch (...) {
  }
  markUiChanged();
}

void Engine::Impl::dropCache(bool prefetchedOnly) noexcept {
  try {
    std::vector<FileId> files;
    for (const auto& [file, entry] : cache_.entries()) {
      if (!prefetchedOnly || !entry.shown) files.push_back(file);
    }
    for (FileId file : files) evictCached(file);
  } catch (...) {
    for (DisplayCloud& cloud : cache_.takeAll()) releaseCloud(cloud);
  }
}

std::vector<loading::EvictionCandidate> Engine::Impl::evictionCandidates(FileId around) const {
  const std::vector<FileId> window = prefetchWindow(around);
  std::vector<loading::EvictionCandidate> candidates;
  for (const auto& [file, entry] : cache_.entries()) {
    loading::EvictionCandidate c;
    c.file = file;
    c.bytes = entry.bytes;
    c.lastUsed = entry.lastUsed;
    const auto it = std::find(window.begin(), window.end(), file);
    c.rank = it == window.end() ? -1 : static_cast<int>(it - window.begin());
    candidates.push_back(c);
  }
  return candidates;
}

void Engine::Impl::showCloud(DisplayCloud cloud, SwitchCamera camera, bool fromCache) {
  // The cloud on screen until now decides the Smart policy (SPEC 8.7).
  const Bounds3d previousBounds = displayed_ ? displayed_->stats.robustBounds : Bounds3d{};
  stashDisplayed(cloud.file);
  displayed_ = std::move(cloud);
  if (displayed_->file == 0) {
    syntheticLoading_ = false;
  } else {
    requested_ = 0;
    failedFile_ = 0;
    failureBytes_ = 0;
    lastLoadMs_ = (now() - switchedAt_) * 1000.0;
  }
  stopProgress();
  if (!fromCache) {
    lastTimings_ = displayed_->timings;
    lastPublishMs_ = displayed_->publishMs;
  }
  // The first frame after a switch is drawn like an interaction frame: within
  // the point budget, every point 150 ms later (SPEC 8.6). It reaches the
  // screen sooner.
  interacting_ = true;
  timers_.schedule(TimerKind::InteractionSettle, now() + kInteractionSettleSeconds);
  // Measured until this cloud's first frame reaches the screen.
  awaitingFirstFrame_ = displayed_->file != 0;
  firstFrameFromCache_ = fromCache;
  firstFrameId_ = 0;
  // A pending pick refers to the cloud that was replaced.
  if (pick_ && pick_->submitted) abandonPick();
  applySwitchCamera(camera, previousBounds);
  markUiChanged();
  requestRedraw();
  schedulePrefetch();
}

void Engine::Impl::stashDisplayed(FileId incoming) {
  if (!displayed_) return;
  DisplayCloud old = std::move(*displayed_);
  displayed_.reset();
  // The same file again (reloaded after it changed) replaces its old cloud.
  // In overlay mode a cloud that is still visible stays drawn (SPEC 8.8).
  if (old.file != incoming && old.file != 0 && isVisible(old.file) && old.epoch == workspaceEpoch_) {
    overlayClouds_.insert_or_assign(old.file, std::move(old));
  } else if (old.file != incoming && cacheable(old)) {
    cacheCloud(std::move(old), true);
  } else {
    releaseCloud(old);
  }
}

bool Engine::Impl::showFromCache(FileId file, SwitchCamera camera) {
  if (!cache_.contains(file)) return false;
  std::optional<DisplayCloud> cloud = cache_.take(file);
  if (!cloud) return false;
  timers_.cancel(TimerKind::LoadDebounce);
  debounceFile_ = 0;
  showCloud(std::move(*cloud), camera, true);
  startStatCheck(file, false);  // SPEC 8.3: shown at once, checked on disk in the background
  return true;
}

// ---- Prefetch ---------------------------------------------------------------------------------

std::vector<FileId> Engine::Impl::prefetchWindow(FileId around) const {
  // Single mode only; overlay mode does not prefetch (SPEC 8.4).
  if (!cacheEnabled_ || around == 0 || overlay()) return {};
  return loading::prefetchOrder(workspace_.navigation(), around, lastDirection_, kPrefetchReach);
}

void Engine::Impl::retargetJobs(FileId target) {
  if (overlay()) {
    // Loads of visible clouds go on as overlay loads (in full only), others
    // stop; one overlay load at a time, the one furthest along stays.
    LoadJob* keep = nullptr;
    for (auto& job : jobs_) {
      if (job->cancelled || job->file == 0 || job->file == target) continue;
      const bool subset = job->phase != LoadJob::Phase::Header && job->plan.subset;
      if (!isVisible(job->file) || subset) {
        cancelJob(*job);
        continue;
      }
      job->role = LoadJob::Role::Visible;
      job->rank = -1;
      if (keep == nullptr || (job->running() && !keep->running())) keep = job.get();
    }
    for (auto& job : jobs_) {
      if (!job->cancelled && job->role == LoadJob::Role::Visible && job->file != target && job.get() != keep) {
        cancelJob(*job);
      }
    }
    sweepJobs();
    return;
  }
  const std::vector<FileId> window = prefetchWindow(target);
  auto rankOf = [&](FileId file) {
    const auto it = std::find(window.begin(), window.end(), file);
    return it == window.end() ? -1 : static_cast<int>(it - window.begin());
  };
  for (auto& job : jobs_) {
    if (job->cancelled || job->file == 0 || job->file == target) continue;
    const int rank = rankOf(job->file);
    // A stale request becomes a prefetch if its file is a neighbour of the
    // new selection (and loads in full), else it is cancelled (SPEC 8.3).
    const bool subset = job->phase != LoadJob::Phase::Header && job->plan.subset;
    if (rank < 0 || subset) {
      cancelJob(*job);
      continue;
    }
    job->role = LoadJob::Role::Prefetch;
    job->rank = rank;
  }
  // One prefetch at a time: the best placed one stays.
  LoadJob* best = nullptr;
  for (auto& job : jobs_) {
    if (job->cancelled || job->role != LoadJob::Role::Prefetch || job->file == target) continue;
    if (best == nullptr || job->rank < best->rank) best = job.get();
  }
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Prefetch && job->file != target && job.get() != best) {
      cancelJob(*job);
    }
  }
  sweepJobs();
}

void Engine::Impl::schedulePrefetch() {
  if (overlay()) {
    scheduleVisibleLoads();  // the decode slot loads the visible clouds instead (SPEC 8.8)
    return;
  }
  if (!cacheEnabled_ || shutDown_ || memoryPressure_ > 0) return;
  if (selected_ == 0 || requested_ != 0 || !displayed_ || displayed_->file != selected_) return;
  if (requestJob() != nullptr || prefetchJob() != nullptr) return;
  const std::vector<FileId> order = prefetchWindow(selected_);
  for (size_t rank = 0; rank < order.size(); ++rank) {
    const FileId file = order[rank];
    if (cache_.contains(file) || prefetchSkipped_.count(file) != 0) continue;
    const bool busy = std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& j) { return j->file == file; });
    if (busy) continue;  // a cancelled job of it is still running
    const workspace::FileEntry* entry = workspace_.find(file);
    if (entry == nullptr || entry->loadFailed || entry->meta != workspace::MetaState::Ready || !entry->header) continue;
    if (startJob(file, LoadJob::Role::Prefetch, static_cast<int>(rank), SwitchCamera::Policy, false) != nullptr) {
      return;
    }
  }
}

// ---- Cancelling and failing -------------------------------------------------------------------

void Engine::Impl::cancelRequests() noexcept {
  for (auto& job : jobs_) {
    if (!job->cancelled && job->role == LoadJob::Role::Request && job->file != 0) cancelJob(*job);
  }
  sweepJobs();
}

void Engine::Impl::dropLoadRequests() noexcept {
  cancelRequests();
  timers_.cancel(TimerKind::LoadDebounce);
  debounceFile_ = 0;
  stopProgress();
}

bool Engine::Impl::cancelLoad() {
  // Esc (SPEC 8.4): invalidate the request first, then cancel the job. A
  // result already queued is dropped by the version checks.
  if (requested_ == 0 && requestJob() == nullptr && debounceFile_ == 0) return false;
  ++viewRequestId_;
  abandonPick();  // a pick of the old request must not touch the view
  dropLoadRequests();
  requested_ = 0;
  cancelledStatus_ = true;
  markUiChanged();
  requestRedraw();
  jobEnded();
  return true;
}

void Engine::Impl::failRequest(FileId file, FileError error, uint64_t requiredBytes) {
  if (file != 0 && file == requested_) {
    // A failed same-path reload invalidates the previous revision. A different
    // file can still serve as the dimmed fallback in single mode.
    if (displayed_ && displayed_->file == file) {
      abandonPick();
      releaseCloud(*displayed_);
      displayed_.reset();
    }
    requested_ = 0;
    failedFile_ = file;
    failure_ = error;
    failureBytes_ = requiredBytes;
    stopProgress();
  }
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::stopProgress() noexcept {
  if (showProgress_) markUiChanged();
  showProgress_ = false;
  timers_.cancel(TimerKind::LoadProgress);
}

// ---- Memory pressure and the debug switch -------------------------------------------------------

void Engine::Impl::onMemoryPressure(int32_t level) {
  const int32_t previous = memoryPressure_;
  memoryPressure_ = std::clamp(level, 0, 2);
  if (memoryPressure_ > 0) {
    // warning: drop what was prefetched; critical: keep only what is on screen
    // (and the visible cloud being requested) (SPEC 8.4).
    if (LoadJob* job = prefetchJob()) cancelJob(*job);
    sweepJobs();
    dropCache(/*prefetchedOnly=*/memoryPressure_ == 1);
  } else if (previous > 0) {
    schedulePrefetch();
  }
  markUiChanged();
}

void Engine::Impl::debugSetCacheEnabled(bool enabled) {
  if (enabled == cacheEnabled_) return;
  cacheEnabled_ = enabled;
  prefetchSkipped_.clear();
  if (!enabled) {
    if (LoadJob* job = prefetchJob()) cancelJob(*job);
    sweepJobs();
    dropCache(false);
  } else {
    schedulePrefetch();
  }
  markUiChanged();
}

// ---- Change detection (SPEC 8.3) -----------------------------------------------------------

void Engine::Impl::startStatCheck(FileId file, bool fromReload) {
  const workspace::FileEntry* entry = workspace_.find(file);
  if (!entry && !fromReload) return;
  const std::filesystem::path path = entry ? workspace_.absolutePath(*entry) : workspace_.root() / singleFileName_;
  const uint64_t epoch = workspaceEpoch_;
  const uint64_t checkId = ++nextStatCheck_;
  const bool addedFile = entry && entry->groupId == 0;
  const bool submitted = io_->submit([this, epoch, file, fromReload, path, checkId, addedFile] {
    StatChecked ev;
    ev.epoch = epoch;
    ev.checkId = checkId;
    ev.file = file;
    ev.fromReload = fromReload;
    ev.revision = io::statRevision(path, ev.error);
    if (addedFile && ev.error.ok()) {
      std::error_code ec;
      const auto target = std::filesystem::canonical(path, ec);
      if (!ec) ev.canonicalPath = target.string();
    }
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (submitted) pendingStats_[file] = checkId;
}

void Engine::Impl::handleEvent(StatChecked& e) {
  if (e.epoch != workspaceEpoch_) return;
  const auto pending = pendingStats_.find(e.file);
  if (pending == pendingStats_.end() || pending->second != e.checkId) return;
  pendingStats_.erase(pending);
  workspace::FileEntry* entry = workspace_.find(e.file);
  if (!entry) {
    if (e.fromReload && e.error.ok() && !singleFileName_.empty() &&
        e.file == workspace_.idForRelativePath(singleFileName_)) {
      const auto added = workspace_.addListed({{singleFileName_, e.revision.size, e.revision.mtimeNs}});
      if (added.empty()) return;
      if (selected_ == 0) {
        navigate(added.front(), SwitchCamera::Policy, /*debounce=*/false);
      } else {
        scheduleHeaderReads(added);
        markUiChanged();
      }
    }
    return;
  }
  if (e.error.code == io::ReadErrorCode::NotFound) {
    if (e.fromReload || entry->groupId == 0) {
      removeFile(e.file, /*userExcluded=*/false);
      return;
    }
    evictCached(e.file);
    invalidatePickedPoint(e.file);
    releaseOverlayCloud(e.file, false);
    if (displayed_ && displayed_->file == e.file) {
      releaseCloud(*displayed_);
      displayed_.reset();
    }
    // A cache check keeps the failed row until a refresh or explicit retry.
    entry->meta = workspace::MetaState::Failed;
    entry->metaError = e.error;
    entry->header.reset();
    if (selected_ == e.file) {
      failedFile_ = e.file;
      failure_ = FileError::NotFound;
    }
    workspace_.touch();
    markUiChanged();
    requestRedraw();
    return;
  }
  if (e.fromReload || entry->groupId == 0) {
    if (e.error.ok()) refreshFile(*entry, e.revision, e.canonicalPath);
    return;
  }
  if (e.error.ok() && e.file != selected_) {
    // A visible cloud that is not the active one changed on disk: load it again.
    const auto it = overlayClouds_.find(e.file);
    if (it == overlayClouds_.end() || e.revision == it->second.revision) return;
    invalidatePickedPoint(e.file);
    releaseOverlayCloud(e.file, false);
    entry->meta = workspace::MetaState::Pending;
    entry->header.reset();
    raiseToast(ToastKind::FileReloaded);
    workspace_.touch();
    markUiChanged();
    jobEnded();
    return;
  }
  if (!e.error.ok() || selected_ != e.file || requested_ != 0) return;
  if (displayed_ && displayed_->file == e.file) {
    if (e.revision == displayed_->revision) return;
    // Changed on disk since it was decoded: reload it (SPEC 8.3).
    invalidatePickedPoint(e.file);
    entry->meta = workspace::MetaState::Pending;
    entry->header.reset();
    requested_ = e.file;
    switchedAt_ = now();
    timers_.schedule(TimerKind::LoadProgress, switchedAt_ + kLoadProgressDelaySeconds);
    raiseToast(ToastKind::FileReloaded);
    requestLoad(e.file, SwitchCamera::Policy, true);
    workspace_.touch();
    markUiChanged();
    requestRedraw();
  }
}

}  // namespace pointloom
