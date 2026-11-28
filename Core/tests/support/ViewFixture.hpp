#pragma once

// An Engine on manual executors and a manual clock, for camera, input,
// colour and picking tests (M3). Frames are built like the bridge builds
// them; their pick requests are answered by the CPU reference picker, so the
// whole pick protocol runs without a GPU.

#include <catch_amalgamated.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "facade/EngineImpl.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "support/ManualExecutor.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferencePicker.hpp"

namespace pointloom::test {

/// One record of a hand-made cloud.
struct TestPoint {
  Vec3d xyz;
  float intensity = 0.0f;
  uint32_t rgb = 0xFF808080u;  // 0xAARRGGBB
  uint32_t label = 0;
};

struct TestCloudFields {
  bool intensity = false;
  bool rgb = false;
  bool label = false;
};

/// Writes a binary PCD (x y z as F8, so coordinates survive exactly).
inline void writeTestCloud(const std::filesystem::path& path, const std::vector<TestPoint>& points,
                           TestCloudFields fields = {}) {
  std::filesystem::create_directories(path.parent_path());
  PcdSpec spec;
  spec.format = io::PcdDataFormat::Binary;
  spec.width = points.size();
  spec.fields = {{"x", 'F', 8, 1}, {"y", 'F', 8, 1}, {"z", 'F', 8, 1}};
  if (fields.intensity) spec.fields.push_back({"intensity", 'F', 4, 1});
  if (fields.rgb) spec.fields.push_back({"rgb", 'F', 4, 1});
  if (fields.label) spec.fields.push_back({"label", 'U', 4, 1});
  writePcd(path, spec, [&](uint64_t i, size_t f, uint32_t) -> double {
    const TestPoint& p = points[static_cast<size_t>(i)];
    const std::string& name = spec.fields[f].name;
    if (name == "x") return p.xyz.x;
    if (name == "y") return p.xyz.y;
    if (name == "z") return p.xyz.z;
    if (name == "intensity") return p.intensity;
    if (name == "rgb") return static_cast<double>(p.rgb);
    if (name == "label") return static_cast<double>(p.label);
    return 0.0;
  });
}

/// A flat grid of points (spacing in metres) centred on `center`.
inline std::vector<TestPoint> gridCloud(Vec3d center, int columns, int rows, double spacing) {
  std::vector<TestPoint> points;
  for (int r = 0; r < rows; ++r) {
    for (int c = 0; c < columns; ++c) {
      TestPoint p;
      p.xyz = {center.x + (c - (columns - 1) * 0.5) * spacing, center.y + (r - (rows - 1) * 0.5) * spacing,
               center.z};
      points.push_back(p);
    }
  }
  return points;
}

struct ViewFixture {
  ManualClock clock{1000.0};
  HeapAllocator heap;
  ManualExecutor io;
  ManualExecutor decode;
  TempDir dir;
  std::unique_ptr<Engine> engine;
  int picksAnswered = 0;

  ViewFixture() {
    EngineConfig config;
    config.physicalMemoryBytes = 16ull << 30;
    config.allocator = &heap;
    config.clock = &clock;
    config.ioExecutor = &io;
    config.decodeExecutor = &decode;
    engine = makeEngine(config);
    engine->setViewport(1600, 1000, 2.0f);
  }
  ~ViewFixture() {
    if (engine) engine->shutdown();
  }
  ViewFixture(const ViewFixture&) = delete;
  ViewFixture& operator=(const ViewFixture&) = delete;

  Engine::Impl& impl() { return engineImpl(*engine); }
  const CameraState& cam() { return impl().camera(); }
  std::filesystem::path file(const std::string& name) const { return dir.path() / name; }
  UiSnapshot snap() { return engine->snapshot(); }
  FileId idOf(const std::string& relativePath) { return impl().workspace().idForRelativePath(relativePath); }

  /// Runs every background job and processes every event until nothing moves.
  void pump() {
    for (int i = 0; i < 200; ++i) {
      const size_t ran = io.runAll() + decode.runAll();
      engine->processPendingEvents();
      if (ran == 0 && impl().queuedEventCount() == 0 && io.pending() == 0 && decode.pending() == 0) return;
    }
    FAIL("pump did not settle");
  }

  /// Opens the fixture folder and waits until its first file is on screen.
  void openFolder() {
    REQUIRE(engine->openFolder(dir.path().c_str()) == OpenResult::Opened);
    pump();
  }

  /// Selects a file (a click on its row) and waits until it is shown.
  void select(const std::string& name, bool doubleClick = false) {
    clock.advance(1.0);  // not debounced
    engine->selectFile(idOf(name), doubleClick);
    pump();
  }

  /// Lets every pending timer run, advancing the clock to each deadline in turn.
  void settleTimers() {
    for (int i = 0; i < 100; ++i) {
      const double wait = engine->nextDeadline();
      if (wait < 0.0) return;
      clock.advance(wait + 1e-6);
      engine->processPendingEvents();
    }
  }

  bool key(Key k, bool down = true, uint32_t modifiers = 0, Focus focus = Focus::Viewport, bool repeat = false) {
    KeyEvent e;
    e.key = k;
    e.down = down;
    e.modifiers = modifiers;
    e.repeat = repeat;
    return engine->handleKey(e, focus);
  }

  void pointer(PointerKind kind, float x, float y, float dx = 0.0f, float dy = 0.0f, uint32_t modifiers = 0,
               int clickCount = 1) {
    PointerEvent e;
    e.kind = kind;
    e.x = x;
    e.y = y;
    e.dx = dx;
    e.dy = dy;
    e.modifiers = modifiers;
    e.clickCount = clickCount;
    engine->handlePointer(e);
  }

  /// A click without movement.
  void click(double x, double y, uint32_t modifiers = 0, int clickCount = 1) {
    pointer(PointerKind::LeftDown, static_cast<float>(x), static_cast<float>(y), 0, 0, modifiers, clickCount);
    pointer(PointerKind::LeftUp, static_cast<float>(x), static_cast<float>(y), 0, 0, modifiers, clickCount);
  }

  void scroll(float dy, bool precise = false, float dx = 0.0f, uint32_t modifiers = 0) {
    PointerEvent e;
    e.kind = PointerKind::Scroll;
    e.dx = dx;
    e.dy = dy;
    e.precise = precise;
    e.modifiers = modifiers;
    engine->handlePointer(e);
  }

  /// Builds a frame as the bridge does and answers its picks like a GPU
  /// backend (unless `answerPicks` is false), then processes the results.
  RenderSceneSnapshot frame(bool answerPicks = true) {
    RenderSceneSnapshot snapshot = buildRenderSnapshot(*engine);
    if (answerPicks) {
      for (const PickRequest& request : snapshot.picks) {
        deliverPickReadback(*engine, renderPickWindow(snapshot, request, [&](AllocationId id) {
                              return static_cast<const PackedPosition*>(heap.data(id));
                            }));
        ++picksAnswered;
      }
      engine->processPendingEvents();
    }
    return snapshot;
  }

  /// Screen position of a world point under the current camera.
  ScreenPoint project(Vec3d world) { return camera::project(cam(), impl().viewport(), world); }
};

}  // namespace pointloom::test
