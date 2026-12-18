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
                                 drawn[i]->positionData});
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
  auto pointOf = [&](uint32_t id, Vec3d* out) {
    for (const PickRange& r : p.ranges) {
      if (id < r.first || id - r.first >= r.count) continue;
      bool stillDrawn = false;
      for (const DisplayCloud* c : drawn) stillDrawn = stillDrawn || c->positions == r.positions;
      if (!stillDrawn || r.data == nullptr) return false;
      const PackedPosition& local = r.data[id - r.first];
      *out = Vec3d{r.origin.x + static_cast<double>(local.x), r.origin.y + static_cast<double>(local.y),
                   r.origin.z + static_cast<double>(local.z)};
      return true;
    }
    return false;
  };
  auto depthOf = [&](uint32_t id) {
    Vec3d w;
    return pointOf(id, &w) ? dot(w - p.eye, p.forward) : std::numeric_limits<double>::infinity();
  };
  const auto ox = static_cast<int32_t>(rb.originXPx);
  const auto oy = static_cast<int32_t>(rb.originYPx);
  const std::optional<render::PickHit> hit =
      p.windowPx > kPickWindowPx
          ? render::selectPickHitInnerFirst(rb.ids, ox, oy, rb.width, rb.height, p.xPx, p.yPx, kPickWindowPx, depthOf)
          : render::selectPickHit(rb.ids, ox, oy, rb.width, rb.height, p.xPx, p.yPx, depthOf);
  Vec3d point;
  const bool found = hit && pointOf(hit->id, &point);
  finishPick(p, found ? &point : nullptr);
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

void Engine::Impl::finishPick(const PendingPick& p, const Vec3d* point) {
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
  if (p.center) startCenterAnimation();
  if (p.purpose == PickPurpose::Click) pickingPivot_ = false;
  raiseToast(ToastKind::PivotSet);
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
