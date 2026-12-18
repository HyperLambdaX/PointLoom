#pragma once

// EngineHost is the App's handle to the engine. It owns everything behind one
// App window: the Metal backend (device, allocator, renderer) and the core
// Engine, and tears them down in the order required by SPEC 7.1. Swift imports
// it as a reference-counted class (SWIFT_SHARED_REFERENCE) and calls the
// Facade through it: every method below forwards 1:1 to pointloom::Engine
// (Facade.hpp), which itself carries no Swift annotations (docs/adr/ADR-019).
// All methods are main-thread only, except that the event callback may be
// invoked by the core on any thread.

#include <swift/bridging>

#include <atomic>
#include <cstdint>
#include <vector>

#include "pointloom/Facade.hpp"

namespace pointloom::mac {
class EngineHost;
struct MetalViewRenderer;
}  // namespace pointloom::mac

void PLEngineHostRetain(pointloom::mac::EngineHost* host) noexcept;
void PLEngineHostRelease(pointloom::mac::EngineHost* host) noexcept;

namespace pointloom::mac {

/// Frame rate of the viewport while it draws continuously (performance panel).
struct FrameStats {
  double framesPerSecond = 0.0;  // 0 when idle or the run is too short for a rate
  double frameIntervalMs = 0.0;  // mean time between completed frames (0 likewise)
  double gpuMs = 0.0;            // mean GPU time per frame
  uint32_t frames = 0;           // frames the numbers cover
};

class SWIFT_SHARED_REFERENCE(PLEngineHostRetain, PLEngineHostRelease) EngineHost {
 public:
  /// Creates the Metal backend (when a device exists) and the Engine.
  /// Main thread only. Returns nullptr if the Engine cannot be created.
  static EngineHost* create(uint64_t physicalMemoryBytes) noexcept SWIFT_RETURNS_RETAINED;

  /// False when no Metal device (or pipeline) is available; the Engine still works.
  bool hasMetal() const noexcept;

  // ---- Facade (forwarded to pointloom::Engine, see Facade.hpp) -------------
  pointloom::OpenResult openFolder(const char* utf8Path) noexcept;
  pointloom::OpenResult openFile(const char* utf8Path) noexcept;
  pointloom::OpenResult addFile(const char* utf8Path, bool overlayInViewport) noexcept;
  pointloom::OpenResult addFolder(const char* utf8Path, bool overlayInViewport) noexcept;
  void removeFile(pointloom::FileId id) noexcept;
  void clearWorkspace() noexcept;
  void setQuery(const char* utf8) noexcept;
  void selectFile(pointloom::FileId id, bool fitActive) noexcept;
  void setVisible(pointloom::FileId id, bool visible) noexcept;
  std::vector<pointloom::FileRow> fileRows() const noexcept;
  void perform(pointloom::Action action) noexcept;
  void setPointSize(float pointSizePt) noexcept;
  void setSwitchPolicy(pointloom::SwitchPolicy policy) noexcept;
  void setLabelPalette(pointloom::LabelPalette palette) noexcept;
  void setCanvasTheme(pointloom::CanvasTheme theme) noexcept;
  void setEyeDomeLighting(bool enabled) noexcept;
  void setSettings(const pointloom::ViewerSettings& settings) noexcept;
  pointloom::ViewerSettings settings() const noexcept;
  pointloom::ViewerSettings defaultSettings() const noexcept;
  void notifyFolderChanged() noexcept;
  void debugLoadSyntheticCloud(uint32_t pointCount) noexcept;
  void debugSetCacheEnabled(bool enabled) noexcept;
  void setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) noexcept;
  bool handleKey(const pointloom::KeyEvent& event, pointloom::Focus focus) noexcept;
  void handlePointer(const pointloom::PointerEvent& event) noexcept;
  void releaseAllInputs() noexcept;
  bool wantsContinuousRedraw() const noexcept;
  double nextDeadline() const noexcept;
  void onMemoryPressure(int32_t level) noexcept;
  void setEventCallback(pointloom::EventCallback callback, void* context) noexcept;
  void processPendingEvents() noexcept;
  pointloom::UiSnapshot snapshot() const noexcept;

  /// Frame rate of the last second of continuous drawing (bridge-side timing).
  FrameStats frameStats() const noexcept;
  /// Frames submitted to the GPU that have not completed yet (bridge-side).
  uint32_t framesInFlight() const noexcept;

  // Diagnostics for tests.
  /// The camera of the next frame as plain numbers, for tests that check that
  /// the view did not move: the world-to-view rotation and the projection
  /// (column-major 4x4 each), then the drawn cloud's origin relative to the eye
  /// (left out when no cloud is drawn). Builds a render snapshot, as a frame does.
  std::vector<float> debugCameraDigest() noexcept;
  static uint64_t liveInstanceCount() noexcept;
  /// Number of times the last reference was dropped off the main thread and
  /// destruction was moved to the main thread.
  static uint64_t deferredDestructionCount() noexcept;
  /// Number of hosts destroyed on a thread other than the main thread (must stay 0).
  static uint64_t offMainDestructionCount() noexcept;

  struct Impl;

 private:
  EngineHost() = default;
  ~EngineHost();
  EngineHost(const EngineHost&) = delete;
  EngineHost& operator=(const EngineHost&) = delete;

  friend void ::PLEngineHostRetain(EngineHost* host) noexcept;
  friend void ::PLEngineHostRelease(EngineHost* host) noexcept;
  friend struct MetalViewRenderer;

  std::atomic<uint32_t> refCount_{1};
  Impl* impl_ = nullptr;
};

}  // namespace pointloom::mac
