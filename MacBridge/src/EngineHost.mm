#include "PointLoomBridge/EngineHost.hpp"

#include <dispatch/dispatch.h>
#include <os/log.h>
#include <pthread.h>

#include <exception>

#include "EngineHostImpl.hpp"

namespace {

std::atomic<uint64_t> gLiveHosts{0};
std::atomic<uint64_t> gDeferredDestructions{0};
std::atomic<uint64_t> gOffMainDestructions{0};

os_log_t bridgeLog() {
  static os_log_t log = os_log_create("io.github.hyperlambdax.pointloom", "bridge");
  return log;
}

}  // namespace

namespace pointloom::mac {

EngineHost* EngineHost::create(uint64_t physicalMemoryBytes) noexcept {
  EngineHost* host = nullptr;
  try {
    host = new EngineHost();
    host->impl_ = new Impl();
    Impl& impl = *host->impl_;

    impl.context = metal::MetalContext::createDefault();
    if (impl.context) {
      try {
        impl.allocator = std::make_unique<metal::MetalAllocator>(impl.context->device());
        impl.renderer = std::make_unique<metal::MetalRenderer>(
            impl.context->device(), MTL::PixelFormatBGRA8Unorm, MTL::PixelFormatDepth32Float);
      } catch (const std::exception& e) {
        os_log_error(bridgeLog(), "Metal backend unavailable: %{public}s", e.what());
        impl.renderer.reset();
        impl.allocator.reset();
        impl.context.reset();
      }
    } else {
      os_log_error(bridgeLog(), "No Metal device; running without rendering");
    }

    EngineConfig config;
    config.physicalMemoryBytes = physicalMemoryBytes;
    config.allocator = impl.allocator.get();  // nullptr -> plain heap memory
    impl.engine = makeEngine(config);
    impl.presentGate->engine = impl.engine.get();
    gLiveHosts.fetch_add(1);
    return host;
  } catch (const std::exception& e) {
    os_log_error(bridgeLog(), "Cannot create the engine: %{public}s", e.what());
  } catch (...) {
    os_log_error(bridgeLog(), "Cannot create the engine");
  }
  if (host != nullptr) {
    delete host->impl_;
    host->impl_ = nullptr;
    delete host;
  }
  return nullptr;
}

EngineHost::~EngineHost() {
  if (impl_ == nullptr) return;
  if (pthread_main_np() == 0) gOffMainDestructions.fetch_add(1);
  // Teardown order (SPEC 7.1): stop event callbacks -> cancel background work
  // -> wait for it and for the GPU to finish with every frame (their
  // completion handlers may still hand pick results to the engine) -> release.
  if (impl_->engine) {
    impl_->engine->setEventCallback(nullptr, nullptr);
    impl_->engine->shutdown();
  }
  if (impl_->allocator) impl_->allocator->waitForAllFrames();
  impl_->presentGate->close();  // late presented handlers no longer reach the engine
  impl_->engine.reset();
  impl_->renderer.reset();
  impl_->allocator.reset();
  impl_->context.reset();
  delete impl_;
  impl_ = nullptr;
  gLiveHosts.fetch_sub(1);
}

bool EngineHost::hasMetal() const noexcept { return impl_ != nullptr && impl_->renderer != nullptr; }

// ---- Facade forwarding ----------------------------------------------------------
// The Engine's methods are noexcept and catch everything themselves.

OpenResult EngineHost::openFolder(const char* utf8Path) noexcept { return impl_->engine->openFolder(utf8Path); }

OpenResult EngineHost::openFile(const char* utf8Path) noexcept { return impl_->engine->openFile(utf8Path); }
OpenResult EngineHost::addFile(const char* utf8Path, bool overlayInViewport) noexcept {
  return impl_->engine->addFile(utf8Path, overlayInViewport);
}
OpenResult EngineHost::addFolder(const char* utf8Path, bool overlayInViewport) noexcept {
  return impl_->engine->addFolder(utf8Path, overlayInViewport);
}
void EngineHost::removeFile(FileId id) noexcept { impl_->engine->removeFile(id); }
void EngineHost::clearWorkspace() noexcept { impl_->engine->clearWorkspace(); }

void EngineHost::setQuery(const char* utf8) noexcept { impl_->engine->setQuery(utf8); }

void EngineHost::selectFile(FileId id, bool fitActive) noexcept { impl_->engine->selectFile(id, fitActive); }

void EngineHost::setVisible(FileId id, bool visible) noexcept { impl_->engine->setVisible(id, visible); }

std::vector<FileRow> EngineHost::fileRows() const noexcept { return impl_->engine->fileRows(); }

void EngineHost::perform(Action action) noexcept { impl_->engine->perform(action); }

void EngineHost::setPointSize(float pointSizePt) noexcept { impl_->engine->setPointSize(pointSizePt); }

void EngineHost::setSwitchPolicy(SwitchPolicy policy) noexcept { impl_->engine->setSwitchPolicy(policy); }

void EngineHost::setLabelPalette(LabelPalette palette) noexcept { impl_->engine->setLabelPalette(palette); }

void EngineHost::setCanvasTheme(CanvasTheme theme) noexcept { impl_->engine->setCanvasTheme(theme); }

void EngineHost::setEyeDomeLighting(bool enabled) noexcept { impl_->engine->setEyeDomeLighting(enabled); }

void EngineHost::setSettings(const ViewerSettings& settings) noexcept { impl_->engine->setSettings(settings); }

ViewerSettings EngineHost::settings() const noexcept { return impl_->engine->settings(); }

ViewerSettings EngineHost::defaultSettings() const noexcept { return impl_->engine->defaultSettings(); }

void EngineHost::notifyFolderChanged() noexcept { impl_->engine->notifyFolderChanged(); }

void EngineHost::debugLoadSyntheticCloud(uint32_t pointCount) noexcept {
  impl_->engine->debugLoadSyntheticCloud(pointCount);
}

void EngineHost::debugSetCacheEnabled(bool enabled) noexcept { impl_->engine->debugSetCacheEnabled(enabled); }

FrameStats EngineHost::frameStats() const noexcept {
  try {
    return impl_->frameTimes->stats();
  } catch (...) {
    return FrameStats{};
  }
}

uint32_t EngineHost::framesInFlight() const noexcept { return impl_->frameTimes->inFlight(); }

void EngineHost::setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) noexcept {
  impl_->engine->setViewport(widthPx, heightPx, backingScale);
}

bool EngineHost::handleKey(const KeyEvent& event, Focus focus) noexcept {
  return impl_->engine->handleKey(event, focus);
}

void EngineHost::handlePointer(const PointerEvent& event) noexcept { impl_->engine->handlePointer(event); }

void EngineHost::releaseAllInputs() noexcept { impl_->engine->releaseAllInputs(); }

bool EngineHost::wantsContinuousRedraw() const noexcept { return impl_->engine->wantsContinuousRedraw(); }

double EngineHost::nextDeadline() const noexcept { return impl_->engine->nextDeadline(); }

void EngineHost::onMemoryPressure(int32_t level) noexcept { impl_->engine->onMemoryPressure(level); }

void EngineHost::setEventCallback(EventCallback callback, void* context) noexcept {
  impl_->engine->setEventCallback(callback, context);
}

void EngineHost::processPendingEvents() noexcept { impl_->engine->processPendingEvents(); }

UiSnapshot EngineHost::snapshot() const noexcept { return impl_->engine->snapshot(); }

std::vector<float> EngineHost::debugCameraDigest() noexcept {
  try {
    const RenderSceneSnapshot snap = buildRenderSnapshot(*impl_->engine);
    std::vector<float> digest(snap.viewRotation.m, snap.viewRotation.m + 16);
    digest.insert(digest.end(), snap.projection.m, snap.projection.m + 16);
    if (!snap.clouds.empty()) {
      const float* rel = snap.clouds.front().originRel;
      digest.insert(digest.end(), rel, rel + 3);
    }
    return digest;
  } catch (...) {
    return {};
  }
}

uint64_t EngineHost::liveInstanceCount() noexcept { return gLiveHosts.load(); }
uint64_t EngineHost::deferredDestructionCount() noexcept { return gDeferredDestructions.load(); }
uint64_t EngineHost::offMainDestructionCount() noexcept { return gOffMainDestructions.load(); }

}  // namespace pointloom::mac

void PLEngineHostRetain(pointloom::mac::EngineHost* host) noexcept {
  host->refCount_.fetch_add(1, std::memory_order_relaxed);
}

void PLEngineHostRelease(pointloom::mac::EngineHost* host) noexcept {
  if (host->refCount_.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
  if (pthread_main_np() != 0) {
    delete host;
    return;
  }
  // The Engine may only be touched on the main thread (ADR-013), so a last
  // release on another thread moves the destruction there.
  gDeferredDestructions.fetch_add(1);
  dispatch_async(dispatch_get_main_queue(), ^{
    delete host;
  });
}
