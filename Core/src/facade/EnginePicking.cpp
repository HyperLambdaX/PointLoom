// Engine: picking the pivot (SPEC 7.3 / 8.7).
//
// A pick is a request in the render snapshot; the GPU backend renders the ids
// of the N x N window around the target with the frame, reads them back and
// hands them to deliverPickReadback() from a Metal thread. The main thread
// validates the result here (pick id, view request, the cloud still drawn) and
// only then changes the pivot: an old pick never touches a newer view.

#include <algorithm>
#include <cmath>
#include <limits>

#include "facade/EngineImpl.hpp"
#include "render/PickSelection.hpp"

namespace pointloom {
namespace {

constexpr uint32_t kPickWindowPx = 15;           // SPEC 7.3
constexpr uint32_t kAutoPickWindowPx = 61;       // SPEC 8.7 level 2, rendered in the same pass
constexpr double kUserPickTimeoutSeconds = 1.0;  // no frame came: drop the pick
constexpr double kAutoPickTimeoutSeconds = 0.25; // fall back and let the gesture go on

}  // namespace

void Engine::Impl::pickReadbackDelivered(PickReadback readback) noexcept {
  try {
    events_.push(PickReadbackEvent{std::move(readback)});
    notifier_.signalPendingWork();
  } catch (...) {
    // Out of memory while enqueuing: the pick times out instead.
  }
}

void Engine::Impl::requestPick(PickPurpose purpose, int32_t xPx, int32_t yPx, bool center) {
  if (!hasDrawnPoints() || !viewport_.valid()) {
    if (purpose == PickPurpose::Auto) {
      resolveAutoPick(nullptr);
    } else {
      raiseToast(ToastKind::NoPointHere);
    }
    return;
  }
  abandonPick();  // one pick at a time: the newer one wins
  PendingPick p;
  p.id = nextPickId_++;
  p.viewRequestId = viewRequestId_;
  p.purpose = purpose;
  p.center = center;
  const auto maxX = static_cast<int32_t>(viewport_.widthPx) - 1;
  const auto maxY = static_cast<int32_t>(viewport_.heightPx) - 1;
  p.xPx = std::clamp(xPx, 0, std::max(maxX, 0));
  p.yPx = std::clamp(yPx, 0, std::max(maxY, 0));
  // An automatic pick renders the wide window at once and looks at its
  // centre first (levels 1 and 2, SPEC 8.7): one frame instead of two.
  p.windowPx = purpose == PickPurpose::Auto ? kAutoPickWindowPx : kPickWindowPx;
  pick_ = std::move(p);
  pickRequestedAt_ = now();
  timers_.schedule(TimerKind::PickTimeout,
                   now() + (purpose == PickPurpose::Auto ? kAutoPickTimeoutSeconds : kUserPickTimeoutSeconds));
  requestRedraw();  // the pick is rendered with the next frame
}

void Engine::Impl::submitPick(RenderSceneSnapshot& snap) {
  if (!pick_ || pick_->submitted || snap.clouds.empty()) return;
  PendingPick& p = *pick_;
  const std::vector<const DisplayCloud*> drawn = drawnClouds();  // same order as snap.clouds
  p.ranges.clear();
  for (size_t i = 0; i < snap.clouds.size() && i < drawn.size(); ++i) {
    const DrawCloud& c = snap.clouds[i];
    if (c.pickPointCount == 0) continue;
    p.ranges.push_back(PickRange{c.pickIdBase, c.pickPointCount, c.positions, drawn[i]->stats.origin,
                                 drawn[i]->positionData, drawn[i]->file, drawn[i]->sourceName});
  }
  if (p.ranges.empty()) return;
  PickRequest r;
  r.pickRequestId = p.id;
  r.viewRequestId = p.viewRequestId;
  r.xPx = static_cast<uint32_t>(p.xPx);
  r.yPx = static_cast<uint32_t>(p.yPx);
  r.windowPx = p.windowPx;
  snap.picks.push_back(r);
  p.submitted = true;
  p.eye = camera_.eyeWorld;
  p.forward = camera::forward(camera_);
}

void Engine::Impl::handleEvent(PickReadbackEvent& e) {
  const PickReadback& rb = e.readback;
  if (!pick_ || !pick_->submitted || rb.pickRequestId != pick_->id) return;  // superseded
  PendingPick p = std::move(*pick_);
  pick_.reset();
  timers_.cancel(TimerKind::PickTimeout);

  // The user switched files, pressed Esc or opened a workspace meanwhile:
  // never change the new view (SPEC 7.3).
  const bool current = rb.viewRequestId == viewRequestId_ && p.viewRequestId == viewRequestId_;
  if (!current || rb.failed) {
    if (p.purpose == PickPurpose::Auto) resolveAutoPick(nullptr);
    return;
  }

  // Global pick id -> display-reconstructed coordinates (origin + local, double).
  // A cloud replaced since the frame cannot be resolved.
  const std::vector<const DisplayCloud*> drawn = drawnClouds();
  auto resolveId = [&](uint32_t id, Vec3d* out, const DisplayCloud** outCloud, uint64_t* outDisplayIndex) {
    for (const PickRange& r : p.ranges) {
      if (id < r.first || id - r.first >= r.count) continue;
      const DisplayCloud* matched = nullptr;
      for (const DisplayCloud* c : drawn) {
        if (c->positions == r.positions) {
          matched = c;
          break;
        }
      }
      if (matched == nullptr || r.data == nullptr) return false;
      const uint64_t localIndex = id - r.first;
      const PackedPosition& local = r.data[localIndex];
      *out = Vec3d{r.origin.x + static_cast<double>(local.x), r.origin.y + static_cast<double>(local.y),
                   r.origin.z + static_cast<double>(local.z)};
      if (outCloud) *outCloud = matched;
      if (outDisplayIndex) *outDisplayIndex = localIndex;
      return true;
    }
    return false;
  };
  auto depthOf = [&](uint32_t id) {
    Vec3d w;
    return resolveId(id, &w, nullptr, nullptr) ? dot(w - p.eye, p.forward) : std::numeric_limits<double>::infinity();
  };
  const auto ox = static_cast<int32_t>(rb.originXPx);
  const auto oy = static_cast<int32_t>(rb.originYPx);
  const std::optional<render::PickHit> hit =
      p.windowPx > kPickWindowPx
          ? render::selectPickHitInnerFirst(rb.ids, ox, oy, rb.width, rb.height, p.xPx, p.yPx, kPickWindowPx, depthOf)
          : render::selectPickHit(rb.ids, ox, oy, rb.width, rb.height, p.xPx, p.yPx, depthOf);
  Vec3d point;
  const DisplayCloud* hitCloud = nullptr;
  uint64_t hitDisplayIndex = 0;
  const bool found = hit && resolveId(hit->id, &point, &hitCloud, &hitDisplayIndex);
  finishPick(p, found ? &point : nullptr, found ? hitCloud : nullptr, hitDisplayIndex);
}

// Explicit camera commands supersede the pick and its gesture. Unlike a
// timeout, they must not resolve an automatic pick by replaying motion.
void Engine::Impl::discardPendingPick() noexcept {
  pick_.reset();
  timers_.cancel(TimerKind::PickTimeout);
  deferred_.reset();
  pivotInspectId_ = 0;  // an accepted record can still finish for the Inspector
}

void Engine::Impl::abandonPick() noexcept {
  if (!pick_) return;
  const PickPurpose purpose = pick_->purpose;
  pick_.reset();
  timers_.cancel(TimerKind::PickTimeout);
  if (purpose != PickPurpose::Auto) return;
  try {
    resolveAutoPick(nullptr);
  } catch (...) {
    deferred_.reset();
  }
}

void Engine::Impl::finishPick(const PendingPick& p, const Vec3d* point, const DisplayCloud* hitCloud,
                              uint64_t displayIndex) {
  lastPickMs_ = (now() - pickRequestedAt_) * 1000.0;
  markUiChanged();
  if (p.purpose == PickPurpose::Auto) {
    resolveAutoPick(point);
    return;
  }
  if (point == nullptr) {
    raiseToast(ToastKind::NoPointHere);  // P mode stays on (SPEC 8.7)
    return;
  }
  // The image does not move; with ⌥ the point then glides to the screen centre.
  setPivot(*point, p.purpose == PickPurpose::ScreenCenter ? PivotSource::ScreenCenter : PivotSource::Picked);
  if (hitCloud != nullptr) startPointRecordRead(*hitCloud, displayIndex, *point);
  if (p.center) startCenterAnimation();
  if (p.purpose == PickPurpose::Click) pickingPivot_ = false;
  raiseToast(ToastKind::PivotSet);
  markUiChanged();
}

namespace {

ScalarKind toPickedScalarKind(char typeChar) noexcept {
  if (typeChar == 'I') return ScalarKind::Signed;
  if (typeChar == 'U') return ScalarKind::Unsigned;
  return ScalarKind::Float;
}

}  // namespace

void Engine::Impl::startPointRecordRead(const DisplayCloud& cloud, uint64_t displayIndex, const Vec3d& displayWorld) {
  PickedPointInfo info;
  info.valid = true;
  info.file = cloud.file;
  info.fileName = cloud.sourceName;
  info.isLas = cloud.format == io::CloudFormat::Las;
  info.displayIndex = displayIndex;
  info.displayWorld = displayWorld;
  info.sourceWorld = displayWorld;
  info.sourceQuantization = cloud.stats.sourceQuantization;
  info.horizontalUnit = toAxisUnitInfo(cloud.horizontalUnit);
  info.verticalUnit = toAxisUnitInfo(cloud.verticalUnit);
  info.geographic = cloud.geographic;

  const bool hasSourceIdx = displayIndex < cloud.indexMap.displayCount();
  if (hasSourceIdx) {
    info.hasSourceIndex = true;
    info.sourceIndex = cloud.indexMap.sourceRecord(displayIndex);
  }

  const workspace::FileEntry* entry = cloud.file != 0 ? workspace_.find(cloud.file) : nullptr;
  const bool canReadSource = hasSourceIdx && entry != nullptr && entry->header && !entry->header->compressed();
  cancelCompressedRead();
  activePickInspectId_ = nextJobId_++;  // reservations share the load job id space
  pivotInspectId_ = activePickInspectId_;

  if (!canReadSource) {
    info.sourceUnavailable = true;
    pickedPoint_ = std::move(info);
    return;
  }

  info.sourceLoading = true;
  pickedPoint_ = std::move(info);
  io::CloudHeader header = *entry->header;
  header.layout.revision = cloud.revision;
  Dataset dataset(workspace_.absolutePath(*entry), std::move(header), cloud.stats.sourceQuantization);
  if (compressedReadId_ && dataset.header().layout.format == io::PcdDataFormat::BinaryCompressed) {
    queuedCompressedRead_ = std::move(dataset);
    return;
  }
  const int lasRgbShift = cloud.format == io::CloudFormat::Las ? (cloud.wideColor ? 8 : 0) : -1;
  submitPointRecordRead(std::move(dataset), lasRgbShift);
}

void Engine::Impl::cancelCompressedRead() noexcept {
  queuedCompressedRead_.reset();
  if (compressedReadCancel_) compressedReadCancel_->store(true, std::memory_order_relaxed);
}

void Engine::Impl::invalidatePickedPoint(FileId file) noexcept {
  if (!pickedPoint_.valid || pickedPoint_.file != file) return;
  cancelCompressedRead();
  pickedPoint_ = {};
  activePickInspectId_ = 0;
  pivotInspectId_ = 0;
}

void Engine::Impl::submitPointRecordRead(Dataset dataset, int lasRgbShift) {
  const uint64_t epoch = workspaceEpoch_;
  const uint64_t inspectId = activePickInspectId_;
  const uint64_t sourceIndex = pickedPoint_.sourceIndex;
  const auto& layout = dataset.header().layout;
  const uint64_t need = layout.format == io::PcdDataFormat::BinaryCompressed
                            ? uint64_t{layout.compressedBytes} + layout.uncompressedBytes
                            : 0;
  bool submitted = false;
  try {
    std::shared_ptr<std::atomic<bool>> cancel;
    if (need) {
      const uint64_t used = ledger_.committedBytes();
      if (used >= ledger_.budget() || need > ledger_.budget() - used) {
        pickedPoint_.sourceLoading = false;
        pickedPoint_.sourceUnavailable = true;
        return;
      }
      cancel = std::make_shared<std::atomic<bool>>(false);
      ledger_.reserve(inspectId, need);
    }
    submitted = io_->submit([this, epoch, inspectId, dataset = std::move(dataset), sourceIndex,
                              need, cancel, lasRgbShift] {
      PointRecordReadEvent ev;
      ev.epoch = epoch;
      ev.inspectId = inspectId;
      try {
        io::ReadControl control;
        control.cancel = cancel.get();
        control.maxTemporaryBytes = need;
        ev.error = dataset.readPointRecord(sourceIndex, ev.record, control, lasRgbShift);
      } catch (const std::bad_alloc&) {
        ev.error.code = io::ReadErrorCode::OutOfMemory;
      } catch (...) {
        ev.error.code = io::ReadErrorCode::Internal;
      }
      events_.push(std::move(ev));
      notifier_.signalPendingWork();
    });
    if (submitted && need) {
      compressedReadId_ = inspectId;
      compressedReadCancel_ = std::move(cancel);
    }
  } catch (...) {
    // Failed to reserve or enqueue. The displayed coordinates remain usable.
  }
  if (!submitted) {
    if (need) ledger_.unreserve(inspectId);
    pickedPoint_.sourceLoading = false;
    pickedPoint_.sourceUnavailable = true;
  }
}

void Engine::Impl::handleEvent(PointRecordReadEvent& e) {
  // Even a cancelled or stale read owns its reservation until the worker
  // returns. Give waiting loads first use of the released memory.
  if (e.inspectId == compressedReadId_) {
    ledger_.unreserve(e.inspectId);
    compressedReadId_ = 0;
    compressedReadCancel_.reset();
    markUiChanged();
    tryStartWaiting();
    if (queuedCompressedRead_) {
      Dataset latest = std::move(*queuedCompressedRead_);
      queuedCompressedRead_.reset();
      submitPointRecordRead(std::move(latest), -1);
    }
  }
  if (e.epoch != workspaceEpoch_ || e.inspectId != activePickInspectId_ || !pickedPoint_.valid) return;
  pickedPoint_.sourceLoading = false;
  if (!e.error.ok()) {
    pickedPoint_.sourceUnavailable = true;
    markUiChanged();
    return;
  }
  const SourcePointRecord& rec = e.record;
  pickedPoint_.sourceLoaded = true;
  pickedPoint_.sourceUnavailable = false;
  pickedPoint_.sourceWorld = rec.position;
  pickedPoint_.hasIntensity = rec.hasIntensity;
  pickedPoint_.intensity = rec.intensity;
  pickedPoint_.hasColor = rec.hasColor;
  pickedPoint_.r = rec.r;
  pickedPoint_.g = rec.g;
  pickedPoint_.b = rec.b;
  pickedPoint_.hasLabel = rec.hasLabel;
  pickedPoint_.label = rec.label;
  pickedPoint_.fields.clear();
  pickedPoint_.fields.reserve(rec.fields.size());
  for (const SourcePointField& sf : rec.fields) {
    PickedPointField f;
    f.name = sf.name;
    f.kind = toPickedScalarKind(sf.typeChar);
    f.count = sf.count;
    f.floats = sf.floats;
    f.signedInts = sf.signedInts;
    f.unsignedInts = sf.unsignedInts;
    pickedPoint_.fields.push_back(std::move(f));
  }
  // Refine the active picked pivot to full source precision so the HUD and
  // Point Inspector show the exact same coordinates.
  if (e.inspectId == pivotInspectId_) {
    camera_.pivotWorld = rec.position;
  }
  markUiChanged();
}

void Engine::Impl::resolveAutoPick(const Vec3d* point) {
  const Vec3d pivot = point != nullptr ? *point : autoPickFallback();
  setPivot(pivot, PivotSource::ScreenCenter);
  if (deferred_) {
    const DeferredMotion motion = *deferred_;
    deferred_.reset();
    if (motion.yaw != 0.0 || motion.pitch != 0.0) applyRotation(motion.yaw, motion.pitch);
    if (motion.worldZYaw != 0.0) applyWorldZRotation(motion.worldZYaw);
    for (const auto& step : motion.trackballSteps) {
      applyTrackballRotation(step.prevX, step.prevY, step.currX, step.currY);
    }
    if (motion.zoom != 1.0) applyZoom(motion.zoom);
  }
  if (hold_ && hold_->continuous) hold_->lastAdvanceAt = now();  // no catch-up jump
}

Vec3d Engine::Impl::autoPickFallback() const noexcept {
  const Vec3d eye = camera_.eyeWorld;
  double distance = 0.0;
  // Level 3: the robust centre of the visible cloud nearest to the view line,
  // when it is in view.
  if (const DisplayCloud* c = nearestDrawnToViewLine()) distance = length(c->stats.robustBounds.center() - eye);
  // Level 4: the distance of the old pivot.
  if (!(distance > camera::kNearPlane)) distance = length(camera_.pivotWorld - eye);
  if (!std::isfinite(distance) || distance <= camera::kNearPlane) distance = 10.0;
  return eye + camera::forward(camera_) * distance;
}

}  // namespace pointloom
