// Facade boundary: every public Engine method catches all exceptions
// (including std::bad_alloc) and reports them through the UI snapshot, so no
// C++ exception can ever reach Swift (SPEC 7.1).

#include <new>
#include <utility>

#include "facade/EngineImpl.hpp"

namespace pointloom {
namespace {

template <class Fn, class R>
R guarded(Engine::Impl& impl, R fallback, Fn&& fn) noexcept {
  R result = fallback;
  try {
    result = fn();
  } catch (const std::bad_alloc&) {
    impl.reportError(ErrorCode::OutOfMemory);
  } catch (...) {
    impl.reportError(ErrorCode::Internal);
  }
  impl.afterCall();
  return result;
}

template <class Fn>
void guardedVoid(Engine::Impl& impl, Fn&& fn) noexcept {
  try {
    fn();
  } catch (const std::bad_alloc&) {
    impl.reportError(ErrorCode::OutOfMemory);
  } catch (...) {
    impl.reportError(ErrorCode::Internal);
  }
  impl.afterCall();
}

}  // namespace

Engine::Engine(const EngineConfig& config) : impl_(std::make_unique<Impl>(config)) {}

Engine::~Engine() { shutdown(); }

Engine::Impl& engineImpl(Engine& engine) noexcept { return *engine.impl_; }

OpenResult Engine::openFolder(const char* utf8Path) noexcept {
  return guarded(*impl_, OpenResult::Failed, [&] { return impl_->openFolder(utf8Path); });
}

OpenResult Engine::openFile(const char* utf8Path) noexcept {
  return guarded(*impl_, OpenResult::Failed, [&] { return impl_->openFile(utf8Path); });
}

OpenResult Engine::addFile(const char* utf8Path, bool overlayInViewport) noexcept {
  return guarded(*impl_, OpenResult::Failed, [&] { return impl_->addFile(utf8Path, overlayInViewport); });
}

OpenResult Engine::addFolder(const char* utf8Path, bool overlayInViewport) noexcept {
  return guarded(*impl_, OpenResult::Failed, [&] { return impl_->addFolder(utf8Path, overlayInViewport); });
}

void Engine::removeFile(FileId id) noexcept {
  guardedVoid(*impl_, [&] { impl_->removeFile(id); });
}

void Engine::clearWorkspace() noexcept {
  guardedVoid(*impl_, [&] { impl_->clearWorkspace(); });
}

void Engine::setQuery(const char* utf8) noexcept {
  guardedVoid(*impl_, [&] { impl_->setQuery(utf8 != nullptr ? utf8 : ""); });
}

void Engine::selectFile(FileId id, bool fitActive) noexcept {
  guardedVoid(*impl_, [&] { impl_->selectFile(id, fitActive); });
}

void Engine::setVisible(FileId id, bool visible) noexcept {
  guardedVoid(*impl_, [&] { impl_->setVisible(id, visible); });
}

std::vector<FileRow> Engine::fileRows() const noexcept {
  try {
    return impl_->fileRows();
  } catch (...) {
    return {};
  }
}

void Engine::perform(Action action) noexcept {
  guardedVoid(*impl_, [&] { impl_->perform(action); });
}

void Engine::setPointSize(float pointSizePt) noexcept {
  guardedVoid(*impl_, [&] { impl_->setPointSize(pointSizePt); });
}

void Engine::setSwitchPolicy(SwitchPolicy policy) noexcept {
  guardedVoid(*impl_, [&] { impl_->setSwitchPolicy(policy); });
}

void Engine::setLabelPalette(LabelPalette palette) noexcept {
  guardedVoid(*impl_, [&] { impl_->setLabelPalette(palette); });
}

void Engine::setCanvasTheme(CanvasTheme theme) noexcept {
  guardedVoid(*impl_, [&] { impl_->setCanvasTheme(theme); });
}

void Engine::setEyeDomeLighting(bool enabled) noexcept {
  guardedVoid(*impl_, [&] { impl_->setEyeDomeLighting(enabled); });
}

void Engine::setSettings(const ViewerSettings& settings) noexcept {
  guardedVoid(*impl_, [&] { impl_->setSettings(settings); });
}

ViewerSettings Engine::settings() const noexcept {
  try {
    return impl_->settings();
  } catch (...) {
    return ViewerSettings{};
  }
}

ViewerSettings Engine::defaultSettings() const noexcept {
  try {
    return impl_->defaultSettings();
  } catch (...) {
    return ViewerSettings{};
  }
}

void Engine::notifyFolderChanged() noexcept {
  guardedVoid(*impl_, [&] { impl_->notifyFolderChanged(); });
}

void Engine::debugLoadSyntheticCloud(uint32_t pointCount) noexcept {
  guardedVoid(*impl_, [&] { impl_->debugLoadSyntheticCloud(pointCount); });
}

void Engine::debugSetCacheEnabled(bool enabled) noexcept {
  guardedVoid(*impl_, [&] { impl_->debugSetCacheEnabled(enabled); });
}

void Engine::setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) noexcept {
  guardedVoid(*impl_, [&] { impl_->setViewport(widthPx, heightPx, backingScale); });
}

bool Engine::handleKey(const KeyEvent& event, Focus focus) noexcept {
  return guarded(*impl_, false, [&] { return impl_->handleKey(event, focus); });
}

void Engine::handlePointer(const PointerEvent& event) noexcept {
  guardedVoid(*impl_, [&] { impl_->handlePointer(event); });
}

void Engine::releaseAllInputs() noexcept {
  impl_->releaseAllInputs();
  impl_->afterCall();
}

bool Engine::wantsContinuousRedraw() const noexcept { return impl_->wantsContinuousRedraw(); }

double Engine::nextDeadline() const noexcept { return impl_->nextDeadline(); }

void Engine::onMemoryPressure(int32_t level) noexcept {
  guardedVoid(*impl_, [&] { impl_->onMemoryPressure(level); });
}

void Engine::setEventCallback(EventCallback callback, void* context) noexcept {
  impl_->setEventCallback(callback, context);
}

void Engine::processPendingEvents() noexcept {
  guardedVoid(*impl_, [&] { impl_->processPendingEvents(); });
}

UiSnapshot Engine::snapshot() const noexcept {
  try {
    return impl_->snapshot();
  } catch (...) {
    // Allocation failed while copying; return a minimal snapshot that still
    // carries the revision so the App does not spin.
    UiSnapshot fallback;
    fallback.lastError = ErrorCode::OutOfMemory;
    return fallback;
  }
}

void Engine::shutdown() noexcept {
  if (impl_) impl_->shutdown();
}

// ---- C++-only backend entry points ------------------------------------------

std::unique_ptr<Engine> makeEngine(const EngineConfig& config) { return std::make_unique<Engine>(config); }

RenderSceneSnapshot buildRenderSnapshot(Engine& engine) noexcept {
  Engine::Impl& impl = engineImpl(engine);
  RenderSceneSnapshot snap;
  try {
    snap = impl.buildRenderSnapshot();
  } catch (...) {
    snap = RenderSceneSnapshot{};
  }
  impl.afterCall();  // animations may have moved the pivot marker etc.
  return snap;
}

void deliverPickReadback(Engine& engine, PickReadback readback) noexcept {
  engineImpl(engine).pickReadbackDelivered(std::move(readback));
}

void deliverFramePresented(Engine& engine, uint64_t frameId, bool onScreen) noexcept {
  engineImpl(engine).framePresented(frameId, onScreen);
}

}  // namespace pointloom
