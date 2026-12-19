// Engine: camera commands, colour modes, the switch policy, animations and the
// UI / render snapshots (SPEC 8.6 / 8.7).

#include <algorithm>
#include <cmath>

#include "facade/EngineImpl.hpp"
#include "pointloom/render/ColorTables.hpp"
#include "render/Overlay.hpp"
#include "render/PointBudget.hpp"

namespace pointloom {
namespace {

constexpr float kMinPointSizePt = 1.0f;
constexpr float kMaxPointSizePt = 8.0f;
constexpr double kCenterAnimationSeconds = 0.200;     // SPEC 8.7: ~200 ms ease
constexpr double kPivotMarkerHoldSeconds = 1.0;       // SPEC 8.7: shown for 1 s, then fades
constexpr double kHoldRotationRadiansPerSecond = degToRad(90.0);  // SPEC 8.5
constexpr double kMaxAnimationStepSeconds = 0.100;    // a stalled frame does not jump
constexpr size_t kLegendRampSamples = 32;

LoadTimings toLoadTimings(const io::DecodeTimings& t, double publishMs) {
  LoadTimings out;
  out.readMs = t.readMs;
  out.decompressMs = t.decompressMs;
  out.decodeMs = t.decodeMs;
  out.shuffleMs = t.shuffleMs;
  out.statsMs = t.statsMs;
  out.totalMs = t.totalMs;
  out.publishMs = publishMs;
  return out;
}

DataFormat toDataFormat(io::PcdDataFormat f) {
  switch (f) {
    case io::PcdDataFormat::Ascii: return DataFormat::Ascii;
    case io::PcdDataFormat::Binary: return DataFormat::Binary;
    case io::PcdDataFormat::BinaryCompressed: return DataFormat::BinaryCompressed;
  }
  return DataFormat::Unknown;
}

ScalarKind toScalarKind(char typeChar) {
  switch (typeChar) {
    case 'I': return ScalarKind::Signed;
    case 'U': return ScalarKind::Unsigned;
    default: return ScalarKind::Float;
  }
}

/// float32 spacing at magnitude `m` (SPEC 8.1): 2^(floor(log2 m) - 23).
double float32Spacing(double m) {
  if (!(m > 0.0) || !std::isfinite(m)) return 0.0;
  return std::ldexp(1.0, std::ilogb(m) - 23);
}

double easeInOut(double u) noexcept {
  u = std::clamp(u, 0.0, 1.0);
  return u < 0.5 ? 4.0 * u * u * u : 1.0 - std::pow(-2.0 * u + 2.0, 3.0) / 2.0;
}

bool hasAttributeFor(ColorMode mode, const DisplayCloud& cloud) noexcept {
  switch (mode) {
    case ColorMode::Intensity: return cloud.intensity != 0;
    case ColorMode::Rgb: return cloud.rgba != 0;
    case ColorMode::Label: return cloud.label != 0;
    case ColorMode::Height:
    case ColorMode::ByCloud: return true;
  }
  return false;
}

/// The range the colour ramp spans, shared by every drawn cloud (SPEC 8.6).
struct SharedRanges {
  Bounds3d heights;  // only z is used: the union of the robust z ranges in metres
  double intensityLo = 0.0;
  double intensityHi = 0.0;
  bool intensityKnown = false;
};

SharedRanges sharedRanges(const std::vector<const DisplayCloud*>& clouds) {
  SharedRanges r;
  for (const DisplayCloud* c : clouds) {
    // Normalize only the colour ramp. Positions stay in source coordinates.
    Bounds3d bounds = c->stats.robustBounds;
    bounds.min.z *= c->verticalUnit.metresPerUnit;
    bounds.max.z *= c->verticalUnit.metresPerUnit;
    r.heights.merge(bounds);
    if (c->intensity != 0 && c->stats.intensityLo && c->stats.intensityHi) {
      if (!r.intensityKnown) {
        r.intensityLo = *c->stats.intensityLo;
        r.intensityHi = *c->stats.intensityHi;
        r.intensityKnown = true;
      } else {
        r.intensityLo = std::min(r.intensityLo, *c->stats.intensityLo);
        r.intensityHi = std::max(r.intensityHi, *c->stats.intensityHi);
      }
    }
  }
  return r;
}

}  // namespace

// ---- Colour modes ---------------------------------------------------------------

ColorMode Engine::Impl::colorModeFor(const DisplayCloud& cloud) const noexcept {
  // SPEC 8.6: the preferred mode when the cloud has the attribute, else RGB
  // when it has colours, else Height.
  if (hasAttributeFor(preferredColorMode_, cloud)) return preferredColorMode_;
  if (cloud.rgba != 0) return ColorMode::Rgb;
  return ColorMode::Height;
}

void Engine::Impl::choosePreferredColorMode(ColorMode mode) {
  preferredColorMode_ = mode;  // remembered even when this file lacks the attribute
  if (displayed_ && !hasAttributeFor(mode, *displayed_)) {
    switch (mode) {
      case ColorMode::Intensity: raiseToast(ToastKind::NoIntensity); break;
      case ColorMode::Rgb: raiseToast(ToastKind::NoColors); break;
      case ColorMode::Label: raiseToast(ToastKind::NoLabels); break;
      default: break;
    }
  }
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::setPointSize(float pointSizePt) {
  if (!std::isfinite(pointSizePt)) return;
  const float size = std::clamp(pointSizePt, kMinPointSizePt, kMaxPointSizePt);
  if (size == pointSizePt_) return;
  pointSizePt_ = size;
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::setSwitchPolicy(SwitchPolicy policy) {
  if (policy == switchPolicy_) return;
  switchPolicy_ = policy;
  markUiChanged();
}

void Engine::Impl::setLabelPalette(LabelPalette palette) {
  if (palette == labelPalette_) return;
  labelPalette_ = palette;
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::setCanvasTheme(CanvasTheme theme) {
  if (theme == canvasTheme_) return;
  canvasTheme_ = theme;
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::setEyeDomeLighting(bool enabled) {
  if (enabled == eyeDomeLighting_) return;
  eyeDomeLighting_ = enabled;
  markUiChanged();
  requestRedraw();
}

std::vector<const DisplayCloud*> Engine::Impl::drawnClouds() const {
  std::vector<const DisplayCloud*> clouds;
  if (displayed_ && displayed_->pointCount > 0) {
    clouds.push_back(&*displayed_);
  }
  // Overlay mode: every other ready visible cloud too, all in row order.
  for (const auto& [file, cloud] : overlayClouds_) {
    if (cloud.pointCount > 0) clouds.push_back(&cloud);
  }
  // Draw denser clouds first so sparser extracted overlays (e.g. wires) win
  // depth ties on coincident coordinates while keeping real 3D occlusion.
  if (clouds.size() > 1) {
    std::sort(clouds.begin(), clouds.end(), [&](const DisplayCloud* a, const DisplayCloud* b) {
      if (a->pointCount != b->pointCount) return a->pointCount > b->pointCount;
      return rowRank(a->file) < rowRank(b->file);
    });
  }
  return clouds;
}

bool Engine::Impl::hasDrawnPoints() const noexcept {
  if (displayed_ && displayed_->pointCount > 0) return true;
  return std::any_of(overlayClouds_.begin(), overlayClouds_.end(),
                     [](const auto& entry) { return entry.second.pointCount > 0; });
}

// ---- Camera commands ---------------------------------------------------------------

double Engine::Impl::activeRadius() const noexcept {
  if (!displayed_) return 0.0;
  return displayed_->stats.robustBounds.halfDiagonal();
}

double Engine::Impl::panFallbackDepth() const noexcept {
  // SPEC 8.7: use the depth of the robust centre of the visible cloud in view
  // nearest to the view line when the pivot is behind the camera.
  if (const DisplayCloud* c = nearestDrawnToViewLine()) {
    const double depth = dot(c->stats.robustBounds.center() - camera_.eyeWorld, camera::forward(camera_));
    if (depth > camera::kNearPlane) return depth;
  }
  if (displayed_ && !displayed_->stats.robustBounds.empty()) {
    const double depth = dot(displayed_->stats.robustBounds.center() - camera_.eyeWorld, camera::forward(camera_));
    if (depth > camera::kNearPlane) return depth;
  }
  return 10.0;
}

bool Engine::Impl::fitActive(bool fullExtent) {
  if (!displayed_) return false;
  const Bounds3d& bounds = fullExtent ? displayed_->stats.sourceBounds : displayed_->stats.robustBounds;
  return frameBounds(bounds, PivotSource::ActiveCenter);
}

LabelPalette Engine::Impl::labelPaletteFor(const DisplayCloud& cloud) const noexcept {
  if (labelPalette_ != LabelPalette::Automatic) return labelPalette_;
  return cloud.format == io::CloudFormat::Las ? LabelPalette::Asprs : LabelPalette::Categorical;
}

bool Engine::Impl::frameBounds(const Bounds3d& bounds, PivotSource source) {
  discardPendingPick();
  settleCamera();
  if (!camera::fitBounds(camera_, viewport_, bounds, source)) {
    raiseToast(ToastKind::NoPoints);
    return false;
  }
  fittedBounds_ = bounds;
  showPivotMarker();
  markUiChanged();
  requestRedraw();
  return true;
}

void Engine::Impl::resetView() {
  if (!displayed_) return;
  settleCamera();
  camera::resetOrientation(camera_, displayed_->stats.principalYaw, displayed_->stats.robustBounds);
  fitActive(false);
}

bool Engine::Impl::canResetPivot() const noexcept {
  return displayed_.has_value() && displayed_->file == selected_ && !displayed_->stats.robustBounds.empty();
}

void Engine::Impl::resetPivot() {
  if (!canResetPivot()) return;
  // Freeze the last drawn pose. Advancing to the event time would move it another frame.
  centering_.reset();
  pickingPivot_ = false;
  discardPendingPick();
  setPivot(displayed_->stats.robustBounds.center(), PivotSource::ActiveCenter);
  raiseToast(ToastKind::PivotReset);
}

void Engine::Impl::setPivot(Vec3d pivot, PivotSource source) {
  pivotInspectId_ = 0;
  // Changing the active file only moves the pivot. Keep any automatic
  // framing of the scene until the user chooses a pivot or moves the camera.
  if (source != PivotSource::ActiveCenter) fittedBounds_ = {};
  camera::setPivotKeepView(camera_, pivot, source);  // the image does not move (SPEC 8.7)
  showPivotMarker();
  markUiChanged();
  requestRedraw();
}

void Engine::Impl::applySwitchCamera(SwitchCamera camera, const Bounds3d& previousBounds) {
  const Bounds3d& next = displayed_->stats.robustBounds;
  if (next.empty()) return;  // no valid points: camera and pivot stay
  settleCamera();
  const auto previousFile = cameraFile_;
  cameraFile_ = displayed_->file;
  if (!previousFile) {
    resetView();
    return;
  }
  if (previousFile == displayed_->file && camera != SwitchCamera::Fit) {
    // The same file again (reloaded after it changed on disk): the view stays;
    // a pivot the user chose stays too.
    if (camera_.pivotSource == PivotSource::ActiveCenter || camera_.pivotSource == PivotSource::None) {
      setPivot(next.center(), PivotSource::ActiveCenter);
    }
    return;
  }
  if (overlay()) {
    // Another active cloud in the same space: the view stays, without a
    // toast; only a double-click on its row frames it (SPEC 8.8).
    if (camera == SwitchCamera::Fit) {
      if (fitActive(false)) raiseToast(ToastKind::Framed);
    } else {
      setPivot(next.center(), PivotSource::ActiveCenter);
    }
    return;
  }

  bool frame = false;
  ToastKind toast = ToastKind::KeptView;
  switch (camera) {
    case SwitchCamera::Fit:
      frame = true;
      toast = ToastKind::Framed;
      break;
    case SwitchCamera::KeepView:
      break;
    case SwitchCamera::Policy:
      switch (switchPolicy_) {
        case SwitchPolicy::AlwaysFrame:
          frame = true;
          toast = ToastKind::Framed;
          break;
        case SwitchPolicy::KeepView:
          break;
        case SwitchPolicy::Smart: {
          // Only the cloud that was actually on screen counts; files skipped
          // while switching quickly were never shown (SPEC 8.7).
          switch (camera::smartFraming(camera_, viewport_, previousBounds, next, smartThreshold_)) {
            case camera::SwitchFraming::DifferentArea:
              frame = true;
              toast = ToastKind::FramedDifferentArea;
              break;
            case camera::SwitchFraming::OutOfView:
              frame = true;
              toast = ToastKind::FramedOutOfView;
              break;
            case camera::SwitchFraming::KeepView:
              break;
          }
          break;
        }
      }
      break;
  }
  if (frame) {
    fitActive(false);
  } else {
    // Keeping the view: the pose stays, the pivot moves to the new cloud (SPEC 8.7).
    setPivot(next.center(), PivotSource::ActiveCenter);
  }
  raiseToast(toast);
}

// ---- Animations and the pivot marker -------------------------------------------------

void Engine::Impl::startCenterAnimation() {
  centering_ = CenterAnimation{camera_.eyeWorld, camera::centeredEye(camera_, camera_.pivotWorld), now()};
  requestRedraw();
}

void Engine::Impl::settleCamera() {
  if (centering_) {
    camera_.eyeWorld = centering_->to;
    centering_.reset();
  }
}

void Engine::Impl::advanceAnimations(double t) {
  if (centering_) {
    const double u = (t - centering_->startAt) / kCenterAnimationSeconds;
    if (u >= 1.0) {
      camera_.eyeWorld = centering_->to;
      centering_.reset();
    } else {
      const double e = easeInOut(u);
      camera_.eyeWorld = centering_->from + (centering_->to - centering_->from) * e;
      // Every operation that keeps the camera changing draws within the point budget (SPEC 8.6).
      interacting_ = true;
      timers_.schedule(TimerKind::InteractionSettle, t + kInteractionSettleSeconds);
    }
  }
  if (hold_ && hold_->continuous && !deferred_) {
    const double dt = std::clamp(t - hold_->lastAdvanceAt, 0.0, kMaxAnimationStepSeconds);
    hold_->lastAdvanceAt = t;
    const double direction = hold_->key == Key::Right ? -1.0 : 1.0;  // like dragging right / left
    if (dt > 0.0) applyWorldZRotation(direction * kHoldRotationRadiansPerSecond * dt);
  }
}

void Engine::Impl::showPivotMarker() {
  markerHoldUntil_ = now() + kPivotMarkerHoldSeconds;
  markerFading_ = false;
  timers_.schedule(TimerKind::PivotMarkerFade, markerHoldUntil_);
  requestRedraw();
}

float Engine::Impl::pivotMarkerAlpha(double t) const noexcept {
  if (pivotMarkerAlways_ || t <= markerHoldUntil_) return 1.0f;
  const double u = (t - markerHoldUntil_) / kPivotMarkerFadeSeconds;
  return u >= 1.0 ? 0.0f : static_cast<float>(1.0 - u);
}

// ---- UI snapshot ----------------------------------------------------------------------

UiSnapshot Engine::Impl::snapshot() const {
  UiSnapshot s;
  s.revision = uiRevision_;
  s.rowsRevision = rowsRevision();
  s.workspaceEpoch = workspaceEpoch_;
  s.canNavigate = canPerform(Action::Next);
  s.workspaceKind = workspace_.kind();
  if (workspace_.kind() != WorkspaceKind::None) {
    s.workspaceFolder = workspace_.root().string();
    for (const auto& g : workspace_.groups()) {
      if (!g.isAddedFiles && !g.root.empty()) s.watchedFolders.push_back(g.root.string());
    }
    for (const auto& parent : workspace_.addedFileParents()) {
      if (std::find(s.watchedFolders.begin(), s.watchedFolders.end(), parent) == s.watchedFolders.end()) {
        s.watchedFolders.push_back(parent);
      }
    }
  }
  if (workspace_.kind() == WorkspaceKind::Folder) {
    s.workspaceName = workspace_.root().filename().string();
    if (s.workspaceName.empty()) s.workspaceName = workspace_.root().string();
  } else if (workspace_.kind() == WorkspaceKind::SingleFile) {
    s.workspaceName = singleFileName_;
  }
  s.totalFiles = static_cast<uint32_t>(workspace_.fileCount());
  s.matchingFiles = static_cast<uint32_t>(workspace_.navigation().size());
  s.scanning = walking_ || pendingHeaderReads_ > 0;
  s.pointSizePt = pointSizePt_;
  s.lastError = lastError_;
  s.errorSerial = errorSerial_;
  s.mode = mode_;
  s.hasData = displayed_.has_value() || !overlayClouds_.empty();
  s.hudVisible = hudVisible_;
  s.inspectorVisible = inspectorVisible_;
  s.perfVisible = perfVisible_;
  s.canBrowseEnclosingFolder = workspace_.kind() == WorkspaceKind::SingleFile;
  s.switchPolicy = switchPolicy_;
  s.labelPalette = labelPalette_;
  s.eyeDomeLighting = eyeDomeLighting_;
  s.pickingPivot = pickingPivot_;
  s.canResetPivot = canResetPivot();

  HudInfo& hud = s.hud;
  hud.selected = selected_;
  hud.requested = requested_;
  hud.displayed = displayed_ ? displayed_->file : 0;
  if (const workspace::FileEntry* e = workspace_.find(hud.selected)) {
    hud.selectedName = e->name;
    hud.selectedFormat = fileFormatOf(*e);
  }
  if (displayed_) hud.displayedName = displayed_->sourceName;
  hud.displayedRemoved = hud.displayed != 0 && workspace_.find(hud.displayed) == nullptr;
  hud.index = workspace_.navigationIndex(selected_) + 1;
  hud.total = static_cast<int32_t>(workspace_.navigation().size());
  hud.visibleCount = static_cast<uint32_t>(visible_.size());
  hud.alignmentNotVerified = overlay() && visible_.size() >= 2;
  if (overlay() && selected_ == 0 && visible_.empty() && workspace_.fileCount() > 0 && !syntheticLoading_ &&
      !displayed_) {
    hud.status = LoadStatus::NoVisibleClouds;
  } else if (requested_ != 0 || syntheticLoading_) {
    hud.status = LoadStatus::Loading;
  } else if (selected_ != 0 && failedFile_ == selected_) {
    hud.status = LoadStatus::Failed;
    hud.failure = failure_;
    hud.requiredBytes = failureBytes_;
    if (const workspace::FileEntry* e = workspace_.find(failedFile_)) hud.failureDetail = failureDetail(*e);
  } else if (cancelledStatus_) {
    hud.status = LoadStatus::Cancelled;
  } else if (displayed_ && displayed_->pointCount == 0) {
    hud.status = LoadStatus::NoPoints;
  } else if (displayed_ && displayed_->subset && displayed_->file == selected_) {
    hud.status = LoadStatus::Subset;
  }
  if (requested_ != 0) {
    hud.showProgress = showProgress_;
    for (const auto& job : jobs_) {
      if (job->cancelled || job->file != requested_) continue;
      if (job->phase == LoadJob::Phase::Decoding && job->header && job->header->pointCount() > 0) {
        const double done = static_cast<double>(job->progress->load(std::memory_order_relaxed));
        hud.loadProgress = static_cast<float>(std::clamp(done / static_cast<double>(job->header->pointCount()), 0.0, 1.0));
      } else if (job->phase == LoadJob::Phase::Shrinking || job->phase == LoadJob::Phase::Publishing) {
        hud.loadProgress = 1.0f;
      }
    }
  }
  hud.toast = toast_;
  hud.pivotWorld = camera_.pivotWorld;
  hud.pivotSource = camera_.pivotSource;

  s.colorMode = preferredColorMode_;
  if (displayed_) {
    const DisplayCloud& cloud = *displayed_;
    const CloudStats& st = cloud.stats;
    hud.sourcePointCount = st.sourcePointCount;
    hud.loadedPointCount = cloud.pointCount;
    hud.extent = st.robustBounds.size();
    hud.horizontalUnit = toAxisUnitInfo(cloud.horizontalUnit);
    hud.verticalUnit = toAxisUnitInfo(cloud.verticalUnit);
    hud.geographic = cloud.geographic;
    hud.sourceQuantization = static_cast<float>(st.sourceQuantization);
    hud.coarseQuantization = st.coarseQuantization();

    s.colorMode = colorModeFor(cloud);
    s.hasIntensity = cloud.intensity != 0;
    s.hasColors = cloud.rgba != 0;
    s.hasLabels = cloud.label != 0;

    // Legend: the active cloud's mode over the range shared by every drawn cloud.
    LegendInfo& legend = s.legend;
    legend.mode = s.colorMode;
    legend.heightUnit = hud.verticalUnit;
    std::vector<const DisplayCloud*> drawn = drawnClouds();
    if (drawn.empty()) drawn.push_back(&cloud);
    const SharedRanges ranges = sharedRanges(drawn);
    if (legend.mode == ColorMode::Height && !ranges.heights.empty()) {
      legend.available = true;
      legend.low = ranges.heights.min.z / cloud.verticalUnit.metresPerUnit;
      legend.high = ranges.heights.max.z / cloud.verticalUnit.metresPerUnit;
      legend.ramp = color::rampSamples(color::heightRamp(canvasTheme_), kLegendRampSamples);
    } else if (legend.mode == ColorMode::Intensity && ranges.intensityKnown) {
      legend.available = true;
      legend.low = ranges.intensityLo;
      legend.high = ranges.intensityHi;
      legend.ramp = color::rampSamples(color::intensityRamp(canvasTheme_), kLegendRampSamples);
    } else if (legend.mode == ColorMode::Label) {
      legend.labelPalette = labelPaletteFor(cloud);
      legend.classes.reserve(st.labelCounts.size());
      for (const LabelCount& c : st.labelCounts) {
        legend.classes.push_back(
            LegendClass{c.value, c.points, color::labelColor(legend.labelPalette, c.value, canvasTheme_)});
      }
      legend.untrackedLabelPoints = st.untrackedLabelPoints;
    }
  }
  s.legend.mode = s.colorMode;
  if (overlay() && s.colorMode == ColorMode::ByCloud) fillCloudLegend(s.legend);
  s.pickedPoint = pickedPoint_;
  fillInspector(s.inspector);
  s.perf.memoryInUseBytes = ledger_.usedBytes();
  s.perf.memoryReservedBytes = ledger_.reservedBytes();
  s.perf.memoryTransientBytes = transientBytes();
  s.perf.memoryBudgetBytes = ledger_.budget();
  s.perf.cachedClouds = static_cast<uint32_t>(cache_.size());
  s.perf.lastFramePoints = lastFramePoints_;
  s.perf.visibleLoadedPoints = hud.loadedPointCount;
  for (const auto& [file, cloud] : overlayClouds_) s.perf.visibleLoadedPoints += cloud.pointCount;
  s.perf.lastLoadMs = lastLoadMs_;
  s.perf.lastDecodeMs = lastTimings_.totalMs;
  s.perf.lastLoad = toLoadTimings(lastTimings_, lastPublishMs_);
  s.perf.lastSwitchToFrameMs = lastSwitchToFrameMs_;
  s.perf.lastSwitchFromCache = lastSwitchFromCache_;
  s.perf.lastSwitchOnScreen = lastSwitchOnScreen_;
  s.perf.switchSamples = switchSamples_;
  s.perf.lastPickMs = lastPickMs_;
  return s;
}

void Engine::Impl::fillInspector(InspectorInfo& in) const {
  // SPEC 9.4: the selected file. What only a load tells comes from its own
  // cloud once it is on screen, never from another file's cloud still shown
  // while it loads, nor from its old cloud while it reloads.
  const FileId subject = selected_ != 0 ? selected_ : (displayed_ ? displayed_->file : 0);
  in.file = subject;
  if (const workspace::FileEntry* e = workspace_.find(subject)) {
    in.name = e->name;
    in.fileFormat = fileFormatOf(*e);
    if (e->header) {
      const io::CloudHeader& h = *e->header;
      in.hasHeader = true;
      in.sourcePointCount = h.pointCount();
      for (const io::FieldDescription& f : h.fieldDescriptions()) {
        in.fields.push_back(InspectorField{f.name, toScalarKind(f.typeChar), f.size, f.count, f.bits});
      }
      for (const io::HeaderWarning& w : h.warnings()) {
        in.warnings.push_back(HeaderWarningInfo{static_cast<HeaderWarningKind>(w.code), w.token, w.line});
      }
      if (h.las) {
        const io::LasInfo& las = *h.las;
        in.hasLas = true;
        in.las.versionMajor = las.versionMajor;
        in.las.versionMinor = las.versionMinor;
        in.las.pointFormat = las.pointFormat;
        in.las.compressed = las.compressed;
        in.las.recordLength = las.recordLength;
        in.las.extraBytes = static_cast<uint16_t>(las.recordLength - las.standardRecordLength);
        in.las.systemIdentifier = las.systemIdentifier;
        in.las.generatingSoftware = las.generatingSoftware;
        in.las.creationDay = las.creationDay;
        in.las.creationYear = las.creationYear;
        in.las.fileSourceId = las.fileSourceId;
        in.las.scale = las.scale;
        in.las.offset = las.offset;
        in.las.headerMin = las.headerMin;
        in.las.headerMax = las.headerMax;
      } else {
        const io::PcdHeader& pcd = h.layout;
        in.format = toDataFormat(pcd.format);
        in.width = static_cast<uint32_t>(std::min<uint64_t>(pcd.width, UINT32_MAX));
        in.height = static_cast<uint32_t>(std::min<uint64_t>(pcd.height, UINT32_MAX));
      }
      const io::CoordinateSystem& crs = h.crs;
      in.crs.source = static_cast<CrsSourceKind>(crs.source);
      in.crs.name = crs.name;
      in.crs.epsg = crs.epsg;
      in.crs.verticalName = crs.verticalName;
      in.crs.verticalEpsg = crs.verticalEpsg;
      in.crs.geographic = crs.geographic;
      in.crs.wkt = crs.wkt;
      in.horizontalUnit = toAxisUnitInfo(crs.horizontal);
      in.verticalUnit = toAxisUnitInfo(crs.vertical);
    }
  }
  const bool loaded = displayed_ && displayed_->file == subject &&
                      (subject == 0 ? !syntheticLoading_ : requested_ != subject);
  if (!loaded) return;
  const DisplayCloud& c = *displayed_;
  const CloudStats& st = c.stats;
  in.loaded = true;
  if (!in.hasHeader) in.sourcePointCount = st.sourcePointCount;
  in.loadedPointCount = c.pointCount;
  in.subset = c.subset;
  in.withheldPointCount = st.withheldPointCount;
  in.origin = st.origin;
  in.sourceBoundsMin = st.sourceBounds.min;
  in.sourceBoundsMax = st.sourceBounds.max;
  in.robustBoundsMin = st.robustBounds.min;
  in.robustBoundsMax = st.robustBounds.max;
  in.sourceQuantization = st.sourceQuantization;
  in.maxLocalHorizontal = st.maxLocalHorizontal;
  in.maxLocalVertical = st.maxLocalVertical;
  in.displayQuantizationHorizontal = float32Spacing(st.maxLocalHorizontal);
  in.displayQuantizationVertical = float32Spacing(st.maxLocalVertical);
  in.displayQuantizationHorizontalMetres = in.displayQuantizationHorizontal * c.horizontalUnit.metresPerUnit;
  in.coarseQuantization = st.coarseQuantization();
  in.largeLocalMagnitude = st.largeLocalMagnitude();
  in.timings = toLoadTimings(c.timings, c.publishMs);
}

// ---- Render snapshot -------------------------------------------------------------------

RenderSceneSnapshot Engine::Impl::buildRenderSnapshot() {
  const double t = now();
  advanceAnimations(t);

  RenderSceneSnapshot snap;
  snap.frameId = ++frameId_;
  snap.viewportWidthPx = static_cast<uint32_t>(viewport_.widthPx);
  snap.viewportHeightPx = static_cast<uint32_t>(viewport_.heightPx);
  snap.backingScale = static_cast<float>(viewport_.backingScale);
  snap.pointSizePx = static_cast<float>(pointSizePt_ * viewport_.backingScale);
  snap.roundPoints = snap.pointSizePx > kRoundPointMinPx;
  snap.theme = canvasTheme_;
  snap.edl.enabled = eyeDomeLighting_;
  snap.edl.radiusPx = static_cast<float>(kEdlRadiusPt * viewport_.backingScale);
  snap.interacting = interacting_;
  snap.viewRotation = toColumnMajor(camera::viewRotation(camera_));
  snap.projection = toColumnMajor(camera::projection(camera_, viewport_));
  const uint64_t previousFramePoints = lastFramePoints_;
  lastFramePoints_ = 0;
  if (!viewport_.valid()) return snap;

  const std::vector<const DisplayCloud*> drawn = drawnClouds();
  const SharedRanges ranges = sharedRanges(drawn);
  // ADR-010: the old cloud stays, dimmed, while the screen does not show the
  // selected file: loading, after Esc, or when the selected file failed (SPEC 8.4).
  // Single mode only: overlay mode draws every visible cloud as it is (SPEC 8.8).
  const bool dimmed = !overlay() && (requested_ != 0 || syntheticLoading_ ||
                                     (selected_ != 0 && displayed_ && displayed_->file != selected_));
  // The point budget while the camera keeps changing (SPEC 8.6).
  std::vector<uint64_t> loaded;
  for (const DisplayCloud* c : drawn) loaded.push_back(c->pointCount);
  const std::vector<uint64_t> shares =
      interacting_ ? render::pointBudgetShares(loaded, pointBudget_) : loaded;
  size_t drawIndex = 0;
  uint64_t nextPickId = 1;
  for (const DisplayCloud* c : drawn) {
    const CloudStats& st = c->stats;
    DrawCloud cloud;
    cloud.positions = c->positions;
    cloud.intensity = c->intensity;
    cloud.rgba = c->rgba;
    cloud.label = c->label;
    cloud.pointCount = shares[drawIndex++];  // a prefix of the block-shuffled buffer
    cloud.pickPointCount = c->pointCount;   // the pick pass draws every point (SPEC 7.3)
    // Camera-relative transform (SPEC 8.6): subtract in double, then convert.
    const Vec3d offset = st.origin - camera_.eyeWorld;
    cloud.originRel[0] = static_cast<float>(offset.x);
    cloud.originRel[1] = static_cast<float>(offset.y);
    cloud.originRel[2] = static_cast<float>(offset.z);
    cloud.colorMode = colorModeFor(*c);
    if (!ranges.heights.empty()) {
      const double metresPerUnit = c->verticalUnit.metresPerUnit;
      cloud.heightLowLocal = static_cast<float>(ranges.heights.min.z / metresPerUnit - st.origin.z);
      cloud.heightHighLocal = static_cast<float>(ranges.heights.max.z / metresPerUnit - st.origin.z);
    }
    if (!(cloud.heightHighLocal > cloud.heightLowLocal)) cloud.heightHighLocal = cloud.heightLowLocal + 1.0f;
    if (ranges.intensityKnown) {
      cloud.intensityLow = static_cast<float>(ranges.intensityLo);
      cloud.intensityHigh = static_cast<float>(ranges.intensityHi);
    }
    if (!(cloud.intensityHigh > cloud.intensityLow)) cloud.intensityHigh = cloud.intensityLow + 1.0f;
    cloud.solidColor = color::cloudColor(c->file, canvasTheme_);
    cloud.labelPalette = labelPaletteFor(*c);
    cloud.dimmed = dimmed;
    // Global pick ids: one contiguous range per cloud, 0 means "no hit" (SPEC 7.3).
    if (nextPickId + cloud.pickPointCount > uint64_t{0xFFFFFFFFu}) {
      cloud.pickPointCount = 0;  // out of ids: this cloud cannot be picked
    }
    cloud.pickIdBase = static_cast<uint32_t>(nextPickId);
    nextPickId += cloud.pickPointCount;
    snap.clouds.push_back(cloud);
    lastFramePoints_ += cloud.pointCount;
  }

  // Overlays: the pivot marker (SPEC 8.7) and the axis gizmo (SPEC 8.6).
  if (!snap.clouds.empty()) {
    const float alpha = pivotMarkerAlpha(t);
    if (alpha > 0.0f && camera::isInFrustum(camera_, viewport_, camera_.pivotWorld)) {
      const ScreenPoint p = camera::project(camera_, viewport_, camera_.pivotWorld);
      render::appendPivotMarker(snap.overlay, p.x, p.y, viewport_.backingScale, alpha, canvasTheme_);
    }
    render::appendAxisGizmo(snap.overlay, camera_, viewport_, canvasTheme_);
  }
  submitPick(snap);
  if (lastFramePoints_ != previousFramePoints) markUiChanged();  // the performance panel shows it
  // The new cloud's first frame: its arrival on screen ends the switch measurement.
  if (awaitingFirstFrame_ && firstFrameId_ == 0 && !snap.clouds.empty()) firstFrameId_ = snap.frameId;
  return snap;
}

}  // namespace pointloom
