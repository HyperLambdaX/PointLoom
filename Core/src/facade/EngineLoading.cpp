// Engine: background loading in M2 (SPEC 8.3 / 8.4, simplified until M4).
//
// Three rules hold until M4 brings the full state machine:
//  - at most one decode at a time: a new request cancels the running job and
//    waits for it to end (its result is dropped by the version checks);
//  - at most two clouds: the one on screen and the one requested; no cache,
//    no prefetch;
//  - replaced clouds are released through the allocator, which defers the
//    free until the GPU no longer uses them.

#include <new>

#include "facade/EngineImpl.hpp"

namespace pointloom {

void Engine::Impl::requestLoad(FileId file, SwitchCamera camera, bool reload) {
  if (!reload && job_ && !job_->cancelled && job_->file == file && job_->epoch == workspaceEpoch_) {
    job_->camera = mergeSwitchCamera(job_->camera, camera);  // already loading this file
    return;
  }
  if (!reload && publishing_ && publishing_->file == file && publishing_->epoch == workspaceEpoch_) {
    publishingCamera_ = mergeSwitchCamera(publishingCamera_, camera);
    return;
  }
  if (job_ || publishing_) {
    if (job_ && (job_->file != file || reload)) cancelJob();
    next_ = NextLoad{file, camera, reload};  // starts when the current job has ended
    return;
  }
  startLoad(file, camera, reload);
}

void Engine::Impl::startLoad(FileId file, SwitchCamera camera, bool reload) {
  workspace::FileEntry* entry = workspace_.find(file);
  if (entry == nullptr) return;
  LoadJob job;
  job.id = nextJobId_++;
  job.file = file;
  job.epoch = workspaceEpoch_;
  job.camera = camera;
  job.cancel = std::make_shared<std::atomic<bool>>(false);
  // The header from the scan is enough unless the file is being reloaded,
  // failed before, or has not been read yet: then stat + read it first.
  if (!reload && !entry->loadFailed && entry->meta == workspace::MetaState::Ready && entry->header) {
    job.header = entry->header;
    job_ = std::move(job);
    startDecode();
  } else {
    startHeaderPhase(std::move(job));
  }
  workspace_.touch();
  markUiChanged();
}

void Engine::Impl::startHeaderPhase(LoadJob job) {
  const workspace::FileEntry* entry = workspace_.find(job.file);
  if (entry == nullptr) return;
  const std::filesystem::path path = workspace_.absolutePath(*entry);
  const uint64_t jobId = job.id;
  const FileId file = job.file;
  job.decoding = false;
  job_ = std::move(job);
  const bool submitted = io_->submit([this, jobId, file, path] {
    LoadHeaderRead ev;
    ev.jobId = jobId;
    ev.result = workspace::readHeaderFor(file, path);
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (!submitted) job_.reset();
}

void Engine::Impl::startDecode() {
  LoadJob& job = *job_;
  const workspace::FileEntry* entry = workspace_.find(job.file);
  if (entry == nullptr || !job.header) {
    job_.reset();
    return;
  }
  // M2 loads whole files; the memory budget and subsets arrive in M4.
  const io::DecodePlan plan = io::planDecode(*job.header);
  io::DecodeTarget target;
  target.capacity = plan.capacity;
  try {
    if (plan.capacity > 0) {
      const Allocation p = allocateTracked(plan.capacity * sizeof(PackedPosition), AllocationKind::Positions);
      job.positions = p.id;
      target.positions = static_cast<PackedPosition*>(p.cpuPtr);
      job.positionData = target.positions;
      if (plan.intensity) {
        const Allocation a = allocateTracked(plan.capacity * sizeof(IntensityValue), AllocationKind::Intensity);
        job.intensity = a.id;
        target.intensity = static_cast<IntensityValue*>(a.cpuPtr);
      }
      if (plan.rgba) {
        const Allocation a = allocateTracked(plan.capacity * sizeof(Rgba8), AllocationKind::Rgba);
        job.rgba = a.id;
        target.rgba = static_cast<Rgba8*>(a.cpuPtr);
      }
      if (plan.label) {
        const Allocation a = allocateTracked(plan.capacity * sizeof(LabelValue), AllocationKind::Label);
        job.label = a.id;
        target.label = static_cast<LabelValue*>(a.cpuPtr);
      }
    }
  } catch (const std::bad_alloc&) {
    LoadJob failed = std::move(*job_);
    job_.reset();
    releaseJobAllocations(failed);
    failRequest(failed.file, FileError::OutOfMemory);
    startNext();
    return;
  }

  job.decoding = true;
  const std::filesystem::path path = workspace_.absolutePath(*entry);
  const uint64_t jobId = job.id;
  const std::shared_ptr<const io::PcdHeader> header = job.header;
  const std::shared_ptr<std::atomic<bool>> cancel = job.cancel;
  const Clock* clock = clock_;
  const bool submitted = decode_->submit([this, jobId, path, header, target, cancel, clock] {
    LoadFinished ev;
    ev.jobId = jobId;
    io::DecodeOptions options;
    options.clock = clock;
    ev.result = io::decodePcd(path, *header, target, options, cancel.get());
    // Worker threads never touch engine state; they only enqueue (ADR-013).
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
  if (!submitted) {
    LoadJob dropped = std::move(*job_);
    job_.reset();
    releaseJobAllocations(dropped);
  }
}

void Engine::Impl::startNext() {
  if (job_ || publishing_ || !next_) return;
  const NextLoad next = *next_;
  next_.reset();
  if (next.file != 0 && next.file == requested_) startLoad(next.file, next.camera, next.reload);
}

void Engine::Impl::cancelJob() noexcept {
  if (!job_) return;
  job_->cancelled = true;
  if (job_->cancel) job_->cancel->store(true, std::memory_order_relaxed);
}

void Engine::Impl::dropLoadRequests() noexcept {
  cancelJob();
  next_.reset();
  timers_.cancel(TimerKind::LoadDebounce);
  debounceFile_ = 0;
}

bool Engine::Impl::cancelLoad() {
  // Esc (SPEC 8.4): invalidate the request first, then cancel the job.
  if (requested_ == 0 && !job_ && debounceFile_ == 0) return false;
  ++viewRequestId_;
  abandonPick();  // a pick of the old request must not touch the view
  dropLoadRequests();
  requested_ = 0;
  cancelledStatus_ = true;
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  return true;
}

void Engine::Impl::releaseJobAllocations(LoadJob& job) noexcept {
  for (AllocationId* id : {&job.positions, &job.intensity, &job.rgba, &job.label}) {
    if (*id != 0) releaseTracked(*id);
    *id = 0;
  }
}

void Engine::Impl::failRequest(FileId file, FileError error) {
  if (file == requested_) {
    requested_ = 0;
    failedFile_ = file;
    failure_ = error;
  }
  workspace_.touch();
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::handleEvent(LoadHeaderRead& e) {
  if (!job_ || job_->id != e.jobId) return;
  if (job_->cancelled || job_->epoch != workspaceEpoch_) {
    job_.reset();
    startNext();
    return;
  }
  workspace::FileEntry* entry = workspace_.find(job_->file);
  if (entry == nullptr) {
    job_.reset();
    startNext();
    return;
  }
  workspace::HeaderReadResult& r = e.result;
  // A file whose decode failed is retried only once it changed (SPEC 8.3).
  if (entry->loadFailed && r.revision == entry->loadFailedRevision) {
    const FileId file = job_->file;
    job_.reset();
    failRequest(file, toFileError(entry->loadError));
    startNext();
    return;
  }
  entry->loadFailed = false;
  entry->metaRevision = r.revision;
  if (!r.error.ok()) {
    entry->meta = workspace::MetaState::Failed;
    entry->metaError = r.error;
    entry->header.reset();
    const FileId file = job_->file;
    job_.reset();
    failRequest(file, toFileError(r.error));
    startNext();
    return;
  }
  entry->meta = workspace::MetaState::Ready;
  entry->metaError = {};
  entry->header = r.header;
  job_->header = std::move(r.header);
  workspace_.touch();
  startDecode();
}

void Engine::Impl::handleEvent(LoadFinished& e) {
  if (!job_ || job_->id != e.jobId) return;
  LoadJob job = std::move(*job_);
  job_.reset();
  io::DecodeResult& r = e.result;

  if (job.cancelled || job.epoch != workspaceEpoch_ || r.cancelled()) {
    releaseJobAllocations(job);
    workspace_.touch();
    markUiChanged();
    startNext();
    return;
  }
  workspace::FileEntry* entry = workspace_.find(job.file);
  if (entry == nullptr) {
    releaseJobAllocations(job);
    startNext();
    return;
  }
  if (r.stale()) {
    // The file changed while it was read: read the header again and retry once.
    releaseJobAllocations(job);
    entry->meta = workspace::MetaState::Pending;
    entry->header.reset();
    if (job.file == requested_ && !job.retriedStale) {
      LoadJob retry;
      retry.id = nextJobId_++;
      retry.file = job.file;
      retry.epoch = workspaceEpoch_;
      retry.camera = job.camera;
      retry.retriedStale = true;
      retry.cancel = std::make_shared<std::atomic<bool>>(false);
      startHeaderPhase(std::move(retry));
      return;
    }
    failRequest(job.file, FileError::Changed);
    startNext();
    return;
  }
  if (!r.ok()) {
    releaseJobAllocations(job);
    entry->loadFailed = true;
    entry->loadError = r.error;
    entry->loadFailedRevision = job.header ? job.header->revision : io::FileRevision{};
    failRequest(job.file, toFileError(r.error));
    startNext();
    return;
  }

  entry->precisionWarning = r.stats.coarseQuantization();
  if (job.header) {  // later refreshes compare against what was decoded
    entry->fileBytes = job.header->revision.size;
    entry->listedMtimeNs = job.header->revision.mtimeNs;
  }
  workspace_.touch();
  if (job.file != requested_) {
    releaseJobAllocations(job);  // superseded meanwhile; no cache in M2
    markUiChanged();
    startNext();
    return;
  }

  DisplayCloud cloud;
  cloud.file = job.file;
  cloud.epoch = job.epoch;
  cloud.positions = job.positions;
  cloud.intensity = job.intensity;
  cloud.rgba = job.rgba;
  cloud.label = job.label;
  cloud.positionData = job.positionData;
  cloud.pointCount = r.stats.loadedPointCount;
  cloud.stats = r.stats;
  cloud.indexMap = std::move(r.indexMap);
  cloud.revision = job.header ? job.header->revision : io::FileRevision{};
  cloud.generateMs = r.timings.totalMs;
  cloud.state = DisplayCloud::State::Publishing;
  lastDecodeMs_ = r.timings.totalMs;
  publishing_ = std::move(cloud);
  publishingCamera_ = job.camera;
  const std::vector<AllocationId> ids = publishing_->allocations();
  unpublished_ = std::unordered_set<AllocationId>(ids.begin(), ids.end());
  if (unpublished_.empty()) {
    finishPublish();  // an empty cloud has nothing to upload
    return;
  }
  for (AllocationId id : ids) allocator_->publish(id);  // completions arrive as events
}

void Engine::Impl::finishPublish() {
  DisplayCloud cloud = std::move(*publishing_);
  publishing_.reset();
  unpublished_.clear();
  const SwitchCamera camera = publishingCamera_;
  publishingCamera_ = SwitchCamera::Policy;
  const bool current = cloud.file == 0
                           ? syntheticLoading_ && cloud.epoch == workspaceEpoch_
                           : cloud.epoch == workspaceEpoch_ && cloud.file == selected_ && cloud.file == requested_;
  if (!current) {
    releaseCloud(cloud);
    markUiChanged();
    startNext();
    return;
  }
  // The cloud on screen until now decides the Smart policy (SPEC 8.7).
  const FileId previousFile = displayed_ ? displayed_->file : 0;
  const Bounds3d previousBounds = displayed_ ? displayed_->stats.robustBounds : Bounds3d{};
  const bool hadPrevious = displayed_.has_value();
  if (displayed_) releaseCloud(*displayed_);
  cloud.state = DisplayCloud::State::Ready;
  displayed_ = std::move(cloud);
  if (displayed_->file == 0) {
    syntheticLoading_ = false;
  } else {
    requested_ = 0;
    lastLoadMs_ = (now() - switchedAt_) * 1000.0;
  }
  // The pending pick refers to the cloud that was replaced.
  if (pick_ && pick_->submitted) abandonPick();
  applySwitchCamera(camera, hadPrevious, previousFile, previousBounds);
  workspace_.touch();
  markUiChanged();
  requestRedraw();
  startNext();
}

void Engine::Impl::startStatCheck(FileId file, bool fromReload) {
  const workspace::FileEntry* entry = workspace_.find(file);
  if (entry == nullptr) return;
  const std::filesystem::path path = workspace_.absolutePath(*entry);
  const uint64_t epoch = workspaceEpoch_;
  io_->submit([this, epoch, file, fromReload, path] {
    StatChecked ev;
    ev.epoch = epoch;
    ev.file = file;
    ev.fromReload = fromReload;
    ev.revision = io::statRevision(path, ev.error);
    events_.push(std::move(ev));
    notifier_.signalPendingWork();
  });
}

void Engine::Impl::handleEvent(StatChecked& e) {
  if (e.epoch != workspaceEpoch_) return;
  workspace::FileEntry* entry = workspace_.find(e.file);
  if (entry == nullptr) return;
  if (e.error.code == io::ReadErrorCode::NotFound) {
    if (e.fromReload && workspace_.kind() == WorkspaceKind::SingleFile) {
      // Reload Folder in single-file mode: the file is gone.
      workspace_.remove(e.file);
      if (selected_ == e.file) {
        dropLoadRequests();
        selected_ = 0;
        requested_ = 0;
      }
      if (displayed_ && displayed_->file == e.file) {
        releaseCloud(*displayed_);
        displayed_.reset();
      }
    } else if (selected_ == e.file) {
      failedFile_ = e.file;
      failure_ = FileError::NotFound;
    }
    workspace_.touch();
    markUiChanged();
    requestRedraw();
    return;
  }
  if (!e.error.ok() || selected_ != e.file || requested_ != 0) return;
  if (displayed_ && displayed_->file == e.file) {
    if (e.revision == displayed_->revision) return;
    // Changed on disk since it was decoded: reload it (SPEC 8.3).
    entry->meta = workspace::MetaState::Pending;
    entry->header.reset();
    requested_ = e.file;
    switchedAt_ = now();
    raiseToast(ToastKind::FileReloaded);
    requestLoad(e.file, SwitchCamera::Policy, true);
    workspace_.touch();
    markUiChanged();
    requestRedraw();
  } else if (e.fromReload && failedFile_ == e.file) {
    navigate(e.file, SwitchCamera::Policy, /*debounce=*/false);  // retried if it changed since it failed
  }
}

}  // namespace pointloom
