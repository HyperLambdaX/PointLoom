// Engine: keys and pointer input (SPEC 8.5 / 8.7).

#include <cmath>

#include "facade/EngineImpl.hpp"
#include "input/KeyMapping.hpp"

namespace pointloom {
namespace {

constexpr double kRotateRadiansPerPoint = degToRad(0.3);
constexpr double kWheelZoomPerLine = 0.12;
constexpr double kArrowHoldSeconds = 0.200;          // then held for 200 ms: continuous
constexpr double kDragThresholdPx = 3.0;             // SPEC 8.5: a click moves at most 3 px
constexpr double kNewGestureGapSeconds = 0.150;      // SPEC 8.7: a scroll after 150 ms starts a new gesture

}  // namespace

// ---- Keys ---------------------------------------------------------------------------

bool Engine::Impl::handleKey(const KeyEvent& event, Focus focus) {
  if (event.key == Key::Left || event.key == Key::Right) return handleArrowKey(event, focus);
  input::KeyContext context;
  context.focus = focus;
  context.pickingPivot = pickingPivot_;
  const std::optional<Action> action = input::mapKey(event.key, event.modifiers, context);
  if (!action) return false;
  if (!canPerform(*action)) {
    // With all clouds hidden, native list navigation would select a row
    // and turn its visibility back on through the selection binding.
    return focus == Focus::List && overlay() &&
           (*action == Action::Next || *action == Action::Previous ||
            *action == Action::NextKeepView || *action == Action::PreviousKeepView);
  }
  if (event.down && (!event.repeat || input::repeatsWhileHeld(*action))) perform(*action);
  return true;  // key-up of a handled key is swallowed too
}

bool Engine::Impl::handleArrowKey(const KeyEvent& event, Focus focus) {
  bool& held = event.key == Key::Left ? leftHeld_ : rightHeld_;
  if (!event.down) {
    // Releasing always stops, wherever the focus went meanwhile (a press in the
    // list, then a click into the search field, then the release).
    const bool wasHeld = held;
    held = false;
    if (hold_ && hold_->key == event.key) stopArrowHold();
    return wasHeld;
  }
  if (!input::isRotateKey(event.key, event.modifiers, focus)) return false;
  if (event.repeat) return true;  // the system's key repeat is ignored (SPEC 8.5)
  held = true;
  settleCamera();
  beginRotateOrZoom();
  hold_ = ArrowHold{event.key, false, 0.0};
  timers_.schedule(TimerKind::RotateHold, now() + kArrowHoldSeconds);
  const double direction = event.key == Key::Right ? -1.0 : 1.0;  // like dragging right / left
  applyWorldZRotation(direction * arrowStepRadians_);
  return true;
}

void Engine::Impl::stopArrowHold() noexcept {
  hold_.reset();
  timers_.cancel(TimerKind::RotateHold);
  requestRedraw();
}

// ---- Pointer ------------------------------------------------------------------------

void Engine::Impl::handlePointer(const PointerEvent& e) {
  switch (e.kind) {
    case PointerKind::LeftDown:
      settleCamera();
      press_ = Press{};
      press_.active = true;
      press_.left = true;
      press_.mode = hasModifier(e.modifiers, Modifier::Shift) ? DragMode::Pan : DragMode::Rotate;
      press_.clickCount = e.clickCount;
      press_.startX = e.x;
      press_.startY = e.y;
      press_.lastX = e.x;
      press_.lastY = e.y;
      if (press_.mode == DragMode::Rotate) beginRotateOrZoom();  // mouse down starts a rotation
      break;
    case PointerKind::RightDown:
      settleCamera();
      press_ = Press{};
      press_.active = true;
      press_.left = false;
      press_.mode = DragMode::Pan;
      press_.startX = e.x;
      press_.startY = e.y;
      press_.lastX = e.x;
      press_.lastY = e.y;
      break;
    case PointerKind::LeftDrag:
    case PointerKind::RightDrag:
      if (!press_.active) break;  // e.g. after releaseAllInputs()
      if (!press_.dragging) {
        press_.pendingDx += e.dx;
        press_.pendingDy += e.dy;
        if (std::hypot(press_.pendingDx, press_.pendingDy) <= kDragThresholdPx) break;  // still a click
        press_.dragging = true;
        const double currX = (e.x != 0.0 || e.y != 0.0) ? e.x : (press_.startX + press_.pendingDx);
        const double currY = (e.x != 0.0 || e.y != 0.0) ? e.y : (press_.startY + press_.pendingDy);
        applyDrag(press_.startX, press_.startY, currX, currY, press_.pendingDx, press_.pendingDy);
        press_.lastX = currX;
        press_.lastY = currY;
      } else {
        const double currX = (e.x != 0.0 || e.y != 0.0) ? e.x : (press_.lastX + e.dx);
        const double currY = (e.x != 0.0 || e.y != 0.0) ? e.y : (press_.lastY + e.dy);
        applyDrag(press_.lastX, press_.lastY, currX, currY, e.dx, e.dy);
        press_.lastX = currX;
        press_.lastY = currY;
      }
      break;
    case PointerKind::LeftUp: {
      const Press press = press_;
      press_ = Press{};
      if (!press.active || !press.left || press.dragging) break;
      // A click (SPEC 8.5 / 8.7): picks in P mode, a double-click always picks.
      const bool center = hasModifier(e.modifiers, Modifier::Alt);
      const auto x = static_cast<int32_t>(std::floor(e.x));
      const auto y = static_cast<int32_t>(std::floor(e.y));
      if (pickingPivot_) {
        requestPick(PickPurpose::Click, x, y, center);
      } else if (press.clickCount >= 2) {
        requestPick(PickPurpose::DoubleClick, x, y, center);
      }
      break;
    }
    case PointerKind::RightUp:
      press_ = Press{};
      break;
    case PointerKind::Scroll: {
      settleCamera();
      const double t = now();
      const bool newGesture = t - lastScrollAt_ > kNewGestureGapSeconds;
      lastScrollAt_ = t;
      if (e.precise && hasModifier(e.modifiers, Modifier::Shift)) {
        applyPan(e.dx, e.dy);  // trackpad: Shift + two-finger slide pans (SPEC 8.5)
        break;
      }
      if (newGesture) beginRotateOrZoom();
      if (e.precise) {
        // Trackpad: a two-finger slide rotates in the active Rotation Mode.
        if (rotationMode_ == RotationMode::Trackball && viewport_.valid()) {
          const double cx = (e.x != 0.0 || e.y != 0.0) ? e.x : viewport_.widthPx * 0.5;
          const double cy = (e.x != 0.0 || e.y != 0.0) ? e.y : viewport_.heightPx * 0.5;
          applyTrackballRotation(cx - e.dx * 0.5, cy - e.dy * 0.5, cx + e.dx * 0.5, cy + e.dy * 0.5);
        } else {
          const double radiansPerPx = (kRotateRadiansPerPoint * rotationSensitivity_) / viewport_.backingScale;
          applyRotation(-e.dx * radiansPerPx, -e.dy * radiansPerPx);
        }
      } else {
        applyZoom(std::exp(-static_cast<double>(e.dy) * kWheelZoomPerLine));
      }
      break;
    }
    case PointerKind::Magnify: {
      settleCamera();
      const double t = now();
      if (t - lastMagnifyAt_ > kNewGestureGapSeconds) beginRotateOrZoom();
      lastMagnifyAt_ = t;
      applyZoom(std::exp(-static_cast<double>(e.magnify)));
      break;
    }
  }
}

void Engine::Impl::releaseAllInputs() noexcept {
  press_ = Press{};
  leftHeld_ = false;
  rightHeld_ = false;
  if (hold_) stopArrowHold();
}

bool Engine::Impl::wantsContinuousRedraw() const noexcept {
  return (hold_ && hold_->continuous) || centering_.has_value() || markerFading_;
}

void Engine::Impl::noteInteraction() noexcept {
  fittedBounds_ = {};
  interacting_ = true;
  timers_.schedule(TimerKind::InteractionSettle, now() + kInteractionSettleSeconds);
  showPivotMarker();  // shown while rotating, panning and zooming (SPEC 8.7)
  requestRedraw();
}

// ---- Camera motion --------------------------------------------------------------------

void Engine::Impl::beginRotateOrZoom() {
  // SPEC 8.7: when a rotation or zoom begins with the pivot off screen (outside
  // the frustum or behind the camera), pick the point at the screen centre
  // first and hold the motion back until it answers.
  // A pick the user asked for is not replaced by an automatic one.
  if (!autoPickOffscreen_ || deferred_ || pick_ || !hasDrawnPoints() || !viewport_.valid()) return;
  if (camera::isInFrustum(camera_, viewport_, camera_.pivotWorld)) return;
  deferred_ = DeferredMotion{};
  requestPick(PickPurpose::Auto, static_cast<int32_t>(viewport_.widthPx / 2.0),
              static_cast<int32_t>(viewport_.heightPx / 2.0), false);
}

void Engine::Impl::applyRotation(double dYaw, double dPitch) {
  if (deferred_) {
    deferred_->yaw += dYaw;
    deferred_->pitch += dPitch;
    return;
  }
  camera::rotate(camera_, dYaw, dPitch);
  noteInteraction();
}

void Engine::Impl::applyWorldZRotation(double dYaw) {
  if (deferred_) {
    deferred_->worldZYaw += dYaw;
    return;
  }
  camera::rotateWorldZ(camera_, dYaw);
  noteInteraction();
}

void Engine::Impl::applyTrackballRotation(double prevX, double prevY, double currX, double currY) {
  if (deferred_) {
    deferred_->trackballSteps.push_back(DeferredMotion::TrackballStep{prevX, prevY, currX, currY});
    return;
  }
  camera::rotateTrackball(camera_, viewport_, prevX, prevY, currX, currY, rotationSensitivity_);
  noteInteraction();
}

void Engine::Impl::applyZoom(double scale) {
  if (!std::isfinite(scale) || scale <= 0.0) return;
  if (deferred_) {
    deferred_->zoom *= scale;
    return;
  }
  camera::zoom(camera_, scale, camera::minZoomDistance(activeRadius()));
  markUiChanged();  // pushing forward past the lower limit moves the pivot too
  noteInteraction();
}

void Engine::Impl::applyPan(double dxPx, double dyPx) {
  // Only the camera moves; the pivot keeps its world position (ADR-009).
  camera::pan(camera_, viewport_, dxPx, dyPx, panFallbackDepth());
  noteInteraction();
}

void Engine::Impl::applyDrag(double prevX, double prevY, double currX, double currY, double dxPx, double dyPx) {
  if (press_.mode == DragMode::Rotate) {
    if (rotationMode_ == RotationMode::Trackball && viewport_.valid()) {
      applyTrackballRotation(prevX, prevY, currX, currY);
    } else {
      const double radiansPerPx = (kRotateRadiansPerPoint * rotationSensitivity_) / viewport_.backingScale;
      applyRotation(-dxPx * radiansPerPx, -dyPx * radiansPerPx);
    }
  } else if (press_.mode == DragMode::Pan) {
    applyPan(dxPx, dyPx);
  }
}

}  // namespace pointloom
