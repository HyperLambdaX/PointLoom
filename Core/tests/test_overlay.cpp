// Overlay mode in M5 (SPEC 8.8, SPEC 10 overlay, ADR-003 / ADR-016): display
// toggles, the active cloud, ↑ / ↓ among the visible clouds, saving and
// restoring the visible set, loading the visible clouds, the memory rules,
// search, Reload Folder, Fit Visible and the By Cloud legend. Background jobs
// run on manual executors, time on a ManualClock.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <string>
#include <tuple>

#include "facade/EngineImpl.hpp"
#include "pointloom/render/ColorTables.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;

namespace {

const Vec3d kHere{500000.0, 3500000.0, 50.0};

struct OverlayFixture : ViewFixture {
  /// `files` clouds f1 ... fN a few metres apart, `points` points each.
  explicit OverlayFixture(int files = 6, int points = 1000) {
    for (int i = 1; i <= files; ++i) write(i, points);
  }
  void write(int i, int points, Vec3d at = {}) {
    const int columns = 40;
    const int rows = (points + columns - 1) / columns;
    const Vec3d center = at.x != 0.0 ? at : kHere + Vec3d{static_cast<double>(i) * 3.0, 0.0, 0.0};
    std::vector<TestPoint> cloud = gridCloud(center, columns, rows, 0.5);
    cloud.resize(static_cast<size_t>(points));
    writeTestCloud(file(name(i)), cloud);
  }
  static std::string name(int i) { return "f" + std::to_string(i) + ".pcd"; }
  FileId f(int i) { return idOf(name(i)); }

  void overlay() {
    REQUIRE(key(Key::O));
    pump();
    REQUIRE(snap().mode == DisplayMode::Overlay);
  }
  void show(int i, bool on = true) {
    engine->setVisible(f(i), on);
    pump();
  }
  void click(int i, bool doubleClick = false) {
    clock.advance(1.0);
    engine->selectFile(f(i), doubleClick);
    pump();
  }
  std::set<FileId> visible() {
    const auto& v = impl().visibleFiles();
    return {v.begin(), v.end()};
  }
  std::set<FileId> ids(std::initializer_list<int> files) {
    std::set<FileId> out;
    for (int i : files) out.insert(f(i));
    return out;
  }
  /// The files the next frame draws.
  std::set<FileId> drawn() {
    std::set<FileId> out;
    if (const DisplayCloud* c = impl().displayedCloud()) out.insert(c->file);
    for (const auto& [file, cloud] : impl().overlayClouds()) out.insert(file);
    return out;
  }
  std::vector<FileId> rowIds() {
    std::vector<FileId> out;
    for (const FileRow& r : engine->fileRows()) out.push_back(r.id);
    return out;
  }
  const FileRow* row(int i) {
    static std::vector<FileRow> rows;
    rows = engine->fileRows();
    for (const FileRow& r : rows) {
      if (r.id == f(i)) return &r;
    }
    return nullptr;
  }
  uint64_t peakOf(const std::string& relativePath, uint64_t maxPoints = std::numeric_limits<uint64_t>::max()) {
    io::CloudHeader h;
    REQUIRE(io::readCloudHeader(file(relativePath), h).ok());
    return io::estimateDecodePeakBytes(h, io::planDecode(h, maxPoints));
  }
  Vec3d centerOf(FileId file) {
    if (const DisplayCloud* c = impl().displayedCloud(); c != nullptr && c->file == file) {
      return c->stats.robustBounds.center();
    }
    const auto it = impl().overlayClouds().find(file);
    REQUIRE(it != impl().overlayClouds().end());
    return it->second.stats.robustBounds.center();
  }
  void requireWithinBudget() {
    INFO("committed " << impl().ledger().committedBytes() << " budget " << impl().ledger().budget());
    REQUIRE(impl().ledger().committedBytes() <= impl().ledger().budget());
  }
};

double distance(Vec3d a, Vec3d b) { return length(a - b); }

}  // namespace

// ---- Toggles and the active cloud ------------------------------------------------------------------

TEST_CASE("overlay mode: a toggle only shows and hides; a click makes a cloud active and visible",
          "[overlay][toggle]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  CHECK(f.visible() == f.ids({1}));  // the current file stays active and visible
  CHECK(f.snap().hud.selected == f.f(1));
  REQUIRE(f.row(1) != nullptr);
  CHECK(f.row(1)->visible);
  CHECK_FALSE(f.row(2)->visible);

  // Turning f4 on draws it; the active cloud and the view request stay (SPEC 8.3).
  const uint64_t request = f.impl().viewRequestId();
  const CameraState before = f.cam();
  f.engine->setVisible(f.f(4), true);
  CHECK(f.row(4)->state == RowState::Loading);  // the user asked for it: it spins
  f.pump();
  CHECK(f.visible() == f.ids({1, 4}));
  CHECK(f.drawn() == f.ids({1, 4}));
  CHECK(f.snap().hud.selected == f.f(1));
  CHECK(f.impl().viewRequestId() == request);
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);  // a non-active cloud never moves the camera
  CHECK(f.cam().pivotWorld.x == before.pivotWorld.x);
  CHECK(f.row(4)->state == RowState::Ready);
  CHECK(f.snap().hud.alignmentNotVerified);

  // A click on a hidden row: active and visible, the view stays, no toast.
  const uint64_t toasts = f.snap().hud.toast.serial;
  f.click(3);
  CHECK(f.visible() == f.ids({1, 3, 4}));
  CHECK(f.snap().hud.selected == f.f(3));
  CHECK(f.snap().hud.displayed == f.f(3));
  CHECK(f.drawn() == f.ids({1, 3, 4}));
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);
  CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
  CHECK(std::fabs(f.cam().pivotWorld.x - f.centerOf(f.f(3)).x) < 1e-9);
  CHECK(f.snap().hud.toast.serial == toasts);  // no "Kept view" in overlay mode

  // A double-click frames it and says so.
  f.click(4, true);
  CHECK(f.snap().hud.selected == f.f(4));
  CHECK(f.snap().hud.toast.kind == ToastKind::Framed);

  // No dimming in overlay mode, whatever loads.
  for (const DrawCloud& c : f.frame().clouds) CHECK_FALSE(c.dimmed);

  // Toggles are ignored in single mode.
  REQUIRE(f.key(Key::O));
  f.engine->setVisible(f.f(5), true);
  CHECK(f.visible().empty());
  CHECK_FALSE(f.row(1)->visible);
}

TEST_CASE("overlay mode: ↑ / ↓ move the active cloud among the visible ones in row order and stop at the ends",
          "[overlay][navigation]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(3);
  f.show(5);
  const CameraState before = f.cam();
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(3));  // f2 is hidden: skipped
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(5));
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // the end: stays, no wrap
  f.pump();
  CHECK(f.snap().hud.selected == f.f(5));
  // ⌘↑ is the same as ↑ in overlay mode.
  REQUIRE(f.key(Key::Up, true, static_cast<uint32_t>(Modifier::Primary), Focus::List));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(3));
  CHECK(f.visible() == f.ids({1, 3, 5}));  // the toggles stay
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);
  CHECK(f.cam().eyeWorld.y == before.eyeWorld.y);
}

TEST_CASE("overlay mode: hiding the active cloud passes it to the nearest visible one, a tie going down",
          "[overlay][toggle]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(3);
  f.show(5);
  f.click(3);
  // f1 and f5 are both two rows away from f3: f5 (below) wins.
  f.show(3, false);
  CHECK(f.snap().hud.selected == f.f(5));
  CHECK(f.visible() == f.ids({1, 5}));
  CHECK(f.drawn() == f.ids({1, 5}));
  CHECK(std::fabs(f.cam().pivotWorld.x - f.centerOf(f.f(5)).x) < 1e-9);
  // Only f1 is left above.
  f.show(5, false);
  CHECK(f.snap().hud.selected == f.f(1));
  // Nothing left: the viewport is empty.
  f.show(1, false);
  UiSnapshot s = f.snap();
  CHECK(s.hud.selected == 0);
  CHECK(s.hud.status == LoadStatus::NoVisibleClouds);
  CHECK(f.drawn().empty());
  CHECK(f.frame().clouds.empty());
  // Keep navigation disabled, but don't let the list select a hidden row.
  CHECK_FALSE(s.canNavigate);
  for (Key key : {Key::Up, Key::Down}) {
    CHECK(f.key(key, true, 0, Focus::List));
    CHECK(f.key(key, false, 0, Focus::List));
    CHECK(f.key(key, true, static_cast<uint32_t>(Modifier::Primary), Focus::List));
    CHECK_FALSE(f.key(key, true, 0, Focus::TextField));
  }
  CHECK(f.snap().hud.selected == 0);
  CHECK(f.visible().empty());
  // The first toggle turned on with nothing visible makes that cloud active.
  f.show(4);
  s = f.snap();
  CHECK(s.hud.selected == f.f(4));
  CHECK(s.hud.displayed == f.f(4));
  CHECK(s.hud.status == LoadStatus::Idle);
  CHECK(f.visible() == f.ids({4}));
  CHECK_FALSE(s.hud.alignmentNotVerified);
}

// ---- The two problems of SPEC 1.1: far apart clouds -------------------------------------------------

TEST_CASE("M5 acceptance: A at (1e6, 1e6, 0) and B at (1e7, 1e7, 0) visible together; the pivot follows the active",
          "[overlay][camera][acceptance]") {
  OverlayFixture f(0);
  f.write(1, 2000, {1e6, 1e6, 0.0});
  f.write(2, 2000, {1e7, 1e7, 0.0});
  f.openFolder();
  f.overlay();
  f.show(2);
  REQUIRE(f.drawn() == f.ids({1, 2}));
  const Vec3d a = f.centerOf(f.f(1));
  const Vec3d b = f.centerOf(f.f(2));

  // Rotating goes round A, the active cloud: its centre keeps its place on screen.
  REQUIRE(f.cam().pivotSource == PivotSource::ActiveCenter);
  REQUIRE(distance(f.cam().pivotWorld, a) < 1e-6);
  const ScreenPoint before = f.project(a);
  const double range = distance(f.cam().eyeWorld, a);
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 900, 520, 100, 20);
  f.pointer(PointerKind::LeftUp, 900, 520);
  f.frame();
  CHECK(distance(f.cam().pivotWorld, a) < 1e-6);
  CHECK(std::fabs(f.project(a).x - before.x) < 0.01);
  CHECK(std::fabs(f.project(a).y - before.y) < 0.01);
  CHECK(std::fabs(distance(f.cam().eyeWorld, a) - range) < 1e-6 * range);

  // Switching the active cloud to B: the image does not jump, the pivot moves to B.
  const CameraState kept = f.cam();
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  f.pump();
  REQUIRE(f.snap().hud.selected == f.f(2));
  CHECK(f.cam().eyeWorld.x == kept.eyeWorld.x);
  CHECK(f.cam().eyeWorld.y == kept.eyeWorld.y);
  CHECK(f.cam().eyeWorld.z == kept.eyeWorld.z);
  CHECK(f.cam().yaw == kept.yaw);
  CHECK(f.cam().pitch == kept.pitch);
  CHECK(distance(f.cam().pivotWorld, b) < 1e-6);

  // F frames B and is not pulled towards A, 12.7 million metres away.
  REQUIRE(f.key(Key::F));
  CHECK(distance(f.cam().pivotWorld, b) < 1e-6);
  CHECK(distance(f.cam().eyeWorld, b) < 1000.0);
  CHECK(camera::isInFrustum(f.cam(), f.impl().viewport(), b));

  // ⇧F frames both: the pivot is the centre of the union.
  REQUIRE(f.key(Key::F, true, static_cast<uint32_t>(Modifier::Shift)));
  const CameraState wide = f.cam();
  f.engine->setViewport(400, 1000, 1.0f);
  CHECK(distance(f.cam().eyeWorld, wide.eyeWorld) > 0);
  CHECK(f.cam().pivotSource == PivotSource::VisibleCenter);
  CHECK(distance(f.cam().pivotWorld, (a + b) * 0.5) < 100.0);
  CHECK(camera::isInFrustum(f.cam(), f.impl().viewport(), a));
  CHECK(camera::isInFrustum(f.cam(), f.impl().viewport(), b));
  // Until F or the active cloud changes.
  REQUIRE(f.key(Key::Up, true, 0, Focus::List));
  f.pump();
  CHECK(f.cam().pivotSource == PivotSource::ActiveCenter);
  CHECK(distance(f.cam().pivotWorld, a) < 1e-6);
  f.engine->setViewport(1600, 1000, 2.0f);
  CHECK(distance(f.cam().eyeWorld, wide.eyeWorld) == 0);
  CHECK(distance(f.cam().pivotWorld, a) < 1e-6);
}

TEST_CASE("restoring a hidden cloud uses the resized viewport", "[overlay][resize]") {
  OverlayFixture f(1);
  f.openFolder();
  f.overlay();
  f.show(1, false);
  REQUIRE(f.drawn().empty());
  f.engine->setViewport(400, 1000, 1.0f);
  f.show(1);
  REQUIRE(f.drawn() == f.ids({1}));
  const CameraState restored = f.cam();
  REQUIRE(f.key(Key::F));
  CHECK(distance(f.cam().eyeWorld, restored.eyeWorld) == 0);
}

TEST_CASE("automatic framing survives a three-cloud overlay and a change of active file", "[overlay][resize]") {
  OverlayFixture f(3);
  f.openFolder();
  f.overlay();
  f.show(2);
  f.show(3);
  const CameraState wide = f.cam();
  f.engine->setViewport(456, 968, 1.0f);
  CHECK(distance(f.cam().eyeWorld, wide.eyeWorld) > 0);
  f.click(2);
  f.click(1);
  f.engine->setViewport(400, 968, 1.0f);
  const CameraState narrow = f.cam();
  REQUIRE(f.key(Key::F));
  CHECK(distance(f.cam().eyeWorld, narrow.eyeWorld) == 0);
  f.scroll(1);
  const CameraState manual = f.cam();
  f.click(3);
  f.engine->setViewport(1600, 1000, 2.0f);
  CHECK(distance(f.cam().eyeWorld, manual.eyeWorld) == 0);
}

TEST_CASE("a far cloud that is cached but hidden never moves the camera", "[overlay][camera]") {
  OverlayFixture f(0);
  f.write(1, 2000, {1e6, 1e6, 0.0});
  f.write(2, 2000, {1e7, 1e7, 0.0});
  f.openFolder();  // single mode prefetches f2: cached, not visible
  REQUIRE(f.impl().cache().contains(f.f(2)));
  const Vec3d a = f.impl().displayedCloud()->stats.robustBounds.center();
  f.overlay();
  REQUIRE(f.key(Key::F));
  CHECK(distance(f.cam().pivotWorld, a) < 1e-6);
  CHECK(distance(f.cam().eyeWorld, a) < 1000.0);
  REQUIRE(f.key(Key::F, true, static_cast<uint32_t>(Modifier::Shift)));
  CHECK(distance(f.cam().pivotWorld, a) < 1e-6);  // ⇧F: only f1 is visible
  CHECK(distance(f.cam().eyeWorld, a) < 1000.0);
}

// ---- Switching modes ------------------------------------------------------------------------------------

TEST_CASE("switching modes keeps the view and saves / restores the visible set", "[overlay][mode]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(3);
  f.show(5);
  f.click(3);
  const CameraState before = f.cam();

  // Overlay -> single: only the active cloud stays on screen.
  REQUIRE(f.key(Key::O));
  f.pump();
  CHECK(f.snap().mode == DisplayMode::Single);
  CHECK(f.drawn() == f.ids({3}));
  CHECK(f.impl().overlayVisibleFiles() == std::unordered_set<FileId>{f.f(1), f.f(3), f.f(5)});
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);
  for (const FileRow& r : f.engine->fileRows()) CHECK_FALSE(r.visible);

  // Browse in single mode to f2, then back to overlay: the saved set plus the current file.
  f.click(2);
  REQUIRE(f.key(Key::O));
  f.pump();
  CHECK(f.visible() == f.ids({1, 2, 3, 5}));
  CHECK(f.snap().hud.selected == f.f(2));
  CHECK(f.drawn() == f.ids({1, 2, 3, 5}));
}

TEST_CASE("entering overlay mode restores as many clouds as fit, in row order, and hides the rest",
          "[overlay][mode][memory]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(2);
  f.show(3);
  // Leave without a cache, so the clouds have to load again.
  f.engine->debugSetCacheEnabled(false);
  REQUIRE(f.key(Key::O));
  f.pump();
  REQUIRE(f.drawn() == f.ids({1}));
  // Room for f2's decode next to f1, not for f3's as well.
  f.impl().setMemoryBudget(f.impl().ledger().committedBytes() + f.peakOf("f2.pcd"));
  REQUIRE(f.key(Key::O));
  CHECK(f.visible() == f.ids({1, 2}));
  CHECK(f.snap().hud.toast.kind == ToastKind::CloudsHidden);
  f.pump();
  CHECK(f.drawn() == f.ids({1, 2}));
  f.requireWithinBudget();
}

// ---- Memory ----------------------------------------------------------------------------------------------

TEST_CASE("overlay mode: a cloud that does not fit next to the visible ones is refused, never a subset",
          "[overlay][memory]") {
  OverlayFixture f(0);
  f.write(1, 1000);
  f.write(2, 1000);
  f.write(3, 64000);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  f.overlay();
  f.show(2);
  REQUIRE(f.drawn() == f.ids({1, 2}));
  // Room for half of f3 (its blocks), not all of it.
  f.impl().setMemoryBudget(f.impl().ledger().committedBytes() + f.peakOf("f3.pcd", 32000));

  // The toggle stays off.
  f.show(3);
  CHECK(f.visible() == f.ids({1, 2}));
  CHECK(f.snap().hud.toast.kind == ToastKind::NotEnoughMemory);
  // A click on its row too: the active cloud stays.
  f.click(3);
  CHECK(f.snap().hud.selected == f.f(1));
  CHECK(f.visible() == f.ids({1, 2}));
  f.requireWithinBudget();

  // Alone on screen it loads like in single mode, as a subset.
  f.show(1, false);
  f.show(2, false);
  REQUIRE(f.snap().hud.status == LoadStatus::NoVisibleClouds);
  f.show(3);
  const UiSnapshot s = f.snap();
  CHECK(s.hud.selected == f.f(3));
  CHECK(s.hud.displayed == f.f(3));
  CHECK(s.hud.status == LoadStatus::Subset);
  f.requireWithinBudget();
}

TEST_CASE("overlay mode: a toggle whose header is not known yet is refused when its load starts",
          "[overlay][memory]") {
  OverlayFixture f(0);
  f.write(1, 1000);
  f.write(2, 64000);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  f.overlay();
  // f2 changed since it was scanned: its header has to be read again.
  f.write(2, 64000, kHere + Vec3d{9.0, 0.0, 0.0});
  workspace::FileEntry* entry = const_cast<workspace::FileEntry*>(f.impl().workspace().find(f.f(2)));
  entry->meta = workspace::MetaState::Pending;
  entry->header.reset();
  f.impl().setMemoryBudget(f.impl().ledger().committedBytes() + f.peakOf("f2.pcd", 32000));
  f.engine->setVisible(f.f(2), true);
  CHECK(f.visible() == f.ids({1, 2}));  // not known yet: on for now
  f.pump();
  CHECK(f.visible() == f.ids({1}));  // its load found it does not fit: off again
  CHECK(f.snap().hud.toast.kind == ToastKind::NotEnoughMemory);
  CHECK_FALSE(f.impl().loadInFlight());
  f.requireWithinBudget();
}

TEST_CASE("visible clouds are never evicted; critical memory pressure keeps them", "[overlay][memory]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(4);
  f.show(5);
  // A request that needs every evictable byte takes the cache, not the visible clouds.
  const uint64_t cached = f.impl().cache().bytes();
  REQUIRE(cached > 0);
  f.impl().setMemoryBudget(f.impl().ledger().committedBytes() - cached + f.peakOf("f6.pcd"));
  f.click(6);
  CHECK(f.drawn() == f.ids({1, 4, 5, 6}));
  CHECK(f.impl().cache().size() == 0);
  f.requireWithinBudget();

  // Hidden again, f4 goes to the cache; critical pressure drops the cache only.
  f.impl().setMemoryBudget(16ull << 30);
  f.show(4, false);
  CHECK(f.impl().cache().contains(f.f(4)));
  f.engine->onMemoryPressure(2);
  CHECK(f.impl().cache().size() == 0);
  CHECK(f.drawn() == f.ids({1, 5, 6}));
  f.engine->onMemoryPressure(0);
  f.pump();
  CHECK(f.impl().cache().size() == 0);  // overlay mode does not prefetch
}

TEST_CASE("overlay mode: the visible clouds share the point budget and load one at a time", "[overlay][budget]") {
  OverlayFixture f(4, 4000);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  f.overlay();
  f.engine->setVisible(f.f(2), true);
  f.engine->setVisible(f.f(3), true);
  f.engine->setVisible(f.f(4), true);
  // One overlay load at a time, in row order; the others wait (and spin).
  size_t visibleJobs = 0;
  for (const auto& job : f.impl().jobs()) {
    if (!job->cancelled && job->role == LoadJob::Role::Visible) {
      ++visibleJobs;
      CHECK(job->file == f.f(2));
    }
  }
  CHECK(visibleJobs == 1);
  CHECK(f.row(4)->state == RowState::Loading);
  f.pump();
  REQUIRE(f.drawn() == f.ids({1, 2, 3, 4}));

  f.impl().setPointBudget(6000);
  REQUIRE(f.key(Key::Left));  // a held arrow keeps the camera changing
  const RenderSceneSnapshot moving = f.frame();
  REQUIRE(f.key(Key::Left, false));
  REQUIRE(moving.clouds.size() == 4);
  uint64_t points = 0;
  for (const DrawCloud& c : moving.clouds) {
    points += c.pointCount;
    CHECK(c.pointCount == 1500);  // shared in proportion to the loaded points
  }
  CHECK(points == 6000);
}

// ---- The active cloud's load ---------------------------------------------------------------------------

TEST_CASE("overlay mode: Esc and failures of the active cloud leave the other visible clouds alone",
          "[overlay][loading]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(2);
  const CameraState before = f.cam();

  // f5 becomes active and loads; f1 and f2 stay drawn at full brightness.
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(5), false);
  UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Loading);
  CHECK(s.hud.selected == f.f(5));
  CHECK(s.hud.displayed == 0);  // "Loading f5", nothing "showing"
  CHECK(f.drawn() == f.ids({1, 2}));
  for (const DrawCloud& c : f.frame().clouds) CHECK_FALSE(c.dimmed);

  // Esc cancels the active cloud's load only.
  REQUIRE(f.key(Key::Escape));
  f.pump();
  s = f.snap();
  CHECK(s.hud.status == LoadStatus::Cancelled);
  CHECK(f.visible() == f.ids({1, 2, 5}));
  CHECK(f.drawn() == f.ids({1, 2}));
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);

  // A broken file as the active cloud: failed, the others unchanged. f5, no
  // longer active but still visible, loads in the background now.
  std::filesystem::resize_file(f.file("f6.pcd"), 300);
  f.click(6);
  s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.hud.selected == f.f(6));
  CHECK(f.row(6)->state == RowState::Failed);
  CHECK(f.drawn() == f.ids({1, 2, 5}));
  for (const DrawCloud& c : f.frame().clouds) CHECK_FALSE(c.dimmed);
  CHECK(f.cam().eyeWorld.x == before.eyeWorld.x);

  // A visible cloud that is loading becomes the request when made active.
  f.engine->setVisible(f.f(4), true);
  const LoadJob* job = nullptr;
  for (const auto& j : f.impl().jobs()) {
    if (!j->cancelled && j->file == f.f(4)) job = j.get();
  }
  REQUIRE(job != nullptr);
  CHECK(job->role == LoadJob::Role::Visible);
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(4), false);
  CHECK(job->role == LoadJob::Role::Request);
  f.pump();
  CHECK(f.snap().hud.displayed == f.f(4));
}

// ---- Search, rows, Reload Folder ------------------------------------------------------------------------

TEST_CASE("overlay mode: a search changes neither the active cloud nor the visible set; the rest are pinned",
          "[overlay][search]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(3);
  f.show(5);
  f.click(3);
  const uint64_t rows = f.snap().rowsRevision;
  f.engine->setQuery("f1");
  UiSnapshot s = f.snap();
  CHECK(s.hud.selected == f.f(3));
  CHECK(f.visible() == f.ids({1, 3, 5}));
  CHECK(s.rowsRevision != rows);
  // Pinned first (f3, f5 in natural order), then the matches (f1).
  const std::vector<FileRow> list = f.engine->fileRows();
  REQUIRE(list.size() == 3);
  CHECK(list[0].id == f.f(3));
  CHECK(list[0].pinned);
  CHECK(list[1].id == f.f(5));
  CHECK(list[1].pinned);
  CHECK(list[2].id == f.f(1));
  CHECK_FALSE(list[2].pinned);
  CHECK(list[2].visible);
  // ↑ / ↓ follow the rows as shown.
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(5));
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(1));
  // Hidden, a pinned row leaves the list.
  f.show(3, false);
  CHECK(f.rowIds() == std::vector<FileId>{f.f(5), f.f(1)});
  // Single mode does not pin.
  REQUIRE(f.key(Key::O));
  CHECK(f.rowIds() == std::vector<FileId>{f.f(1)});
}

TEST_CASE("overlay mode: visible rows remain navigable when every row is pinned", "[overlay][search]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(2);
  f.engine->setQuery("zzz");
  REQUIRE(f.snap().matchingFiles == 0);
  REQUIRE(f.key(Key::Down));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(2));
  REQUIRE(f.key(Key::Up));
  f.pump();
  CHECK(f.snap().hud.selected == f.f(1));
}

TEST_CASE("overlay mode: a cached visible cloud missing on disk leaves the frame", "[overlay][refresh]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.engine->perform(Action::ColorByCloud);
  f.show(2);
  f.show(2, false);
  std::filesystem::remove(f.file("f2.pcd"));
  f.show(2);
  CHECK(f.row(2)->state == RowState::Failed);
  CHECK(f.row(2)->error == FileError::NotFound);
  CHECK(f.snap().legend.clouds.at(1).error == FileError::NotFound);
  CHECK(f.drawn() == f.ids({1}));
  CHECK(f.snap().hud.selected == f.f(1));
  f.write(2, 1600);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.drawn() == f.ids({1, 2}));
  CHECK(f.row(2)->pointCount == 1600);
  CHECK(f.snap().legend.clouds.at(1).error == FileError::None);
}

TEST_CASE("overlay mode: finishing a partial ASCII file retries a failed visible decode", "[overlay][refresh]") {
  OverlayFixture f;
  std::ofstream(f.file("f6.pcd")) << "VERSION 0.7\nFIELDS x y z\nSIZE 4 4 4\nTYPE F F F\n"
                                  << "WIDTH 2\nHEIGHT 1\nPOINTS 2\nDATA ascii\n1 2 3\n4.5000 5.6 ";
  f.openFolder();
  f.overlay();
  f.show(6);
  REQUIRE(f.impl().workspace().find(f.f(6))->loadFailed);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.row(6)->state == RowState::Failed);
  std::ofstream(f.file("f6.pcd"), std::ios::app) << "6.7\n";
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.row(6)->state == RowState::Ready);
  CHECK(f.drawn() == f.ids({1, 6}));
  CHECK(f.snap().perf.visibleLoadedPoints == 1002);
  CHECK(f.snap().hud.selected == f.f(1));
}

TEST_CASE("overlay mode: Reload Folder drops removed visible clouds and reloads changed ones",
          "[overlay][refresh]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(2);
  f.show(4);
  f.click(2);
  // f2 (active) is removed, f4 rewritten with more points.
  std::filesystem::remove(f.file("f2.pcd"));
  f.write(4, 1600);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  // The active cloud passed to the nearest visible row: f1, one row above
  // where f2 was (f4 is two rows below).
  CHECK(f.visible() == f.ids({1, 4}));
  CHECK(f.snap().hud.selected == f.f(1));
  CHECK(f.drawn() == f.ids({1, 4}));
  const auto four = f.impl().overlayClouds().find(f.f(4));
  REQUIRE(four != f.impl().overlayClouds().end());
  CHECK(four->second.pointCount == 1600);  // loaded again

  // Distance counts rows, not visible clouds: rows f1 f3 f4 f5 f6, visible
  // f1 f3 f6. From f3, f1 is one row up and f6 three rows down.
  f.show(4, false);
  f.show(3);
  f.show(6);
  f.click(3);
  f.show(3, false);
  CHECK(f.snap().hud.selected == f.f(1));
}

// ---- Legend ----------------------------------------------------------------------------------------------

TEST_CASE("By Cloud legend: overlay mode only, at most 12 lines with the active cloud, stable colours",
          "[overlay][legend]") {
  OverlayFixture f(14, 100);
  f.openFolder();
  REQUIRE(f.key(Key::Digit5));
  CHECK(f.snap().legend.mode == ColorMode::ByCloud);
  CHECK(f.snap().legend.clouds.empty());  // single mode: no legend
  f.overlay();
  f.show(2);
  LegendInfo legend = f.snap().legend;
  REQUIRE(legend.clouds.size() == 2);
  CHECK(legend.clouds[0].file == f.f(1));
  CHECK(legend.clouds[0].active);
  CHECK(legend.clouds[0].name == "f1.pcd");
  CHECK_FALSE(legend.clouds[1].active);
  CHECK(legend.clouds[1].color.r == color::cloudColor(f.f(2)).r);
  CHECK(legend.moreClouds == 0);
  // The rows carry the same colour: the display toggles are drawn in it.
  for (const FileRow& r : f.engine->fileRows()) {
    CHECK(r.color.r == color::cloudColor(r.id).r);
    CHECK(r.color.g == color::cloudColor(r.id).g);
    CHECK(r.color.b == color::cloudColor(r.id).b);
  }

  for (int i = 3; i <= 14; ++i) f.show(i);
  f.click(14);  // the active cloud is the last row
  legend = f.snap().legend;
  REQUIRE(legend.clouds.size() == 11);  // + "+ 3 more" = 12 lines
  CHECK(legend.moreClouds == 3);
  CHECK(legend.clouds.back().file == f.f(14));
  CHECK(legend.clouds.back().active);
  CHECK(legend.clouds.front().file == f.f(1));

  // The drawn colour is the legend's colour; a Reload Folder keeps both.
  const RenderSceneSnapshot frame = f.frame();
  bool found = false;
  for (const DrawCloud& c : frame.clouds) {
    if (c.solidColor.r == color::cloudColor(f.f(2)).r && c.solidColor.g == color::cloudColor(f.f(2)).g &&
        c.solidColor.b == color::cloudColor(f.f(2)).b) {
      found = true;
    }
  }
  CHECK(found);
  const FileId before = f.f(2);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.f(2) == before);
}

TEST_CASE("a new workspace clears the visible sets and keeps overlay mode", "[overlay][workspace]") {
  OverlayFixture f;
  f.openFolder();
  f.overlay();
  f.show(3);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().mode == DisplayMode::Overlay);
  CHECK(f.visible() == f.ids({1}));  // the first file, active and visible
  CHECK(f.drawn() == f.ids({1}));
  REQUIRE(f.key(Key::O));
  CHECK(f.impl().overlayVisibleFiles() == std::unordered_set<FileId>{f.f(1)});
}

TEST_CASE("overlay mode: denser clouds are drawn first, equal ones in row order", "[overlay][render]") {
  OverlayFixture f(3, 1000);
  f.write(2, 2000);
  f.write(3, 2000);
  f.openFolder();
  f.overlay();
  f.show(2);
  f.show(3);
  REQUIRE(f.drawn() == f.ids({1, 2, 3}));
  // Later clouds win depth ties (8.6), so a sparse extracted cloud stays
  // visible on the dense cloud it came from.
  const RenderSceneSnapshot frame = f.frame();
  REQUIRE(frame.clouds.size() == 3);
  CHECK(frame.clouds[0].pointCount == 2000);
  CHECK(frame.clouds[1].pointCount == 2000);
  CHECK(frame.clouds[2].pointCount == 1000);
  auto colorOf = [](const DrawCloud& c) { return std::tuple{c.solidColor.r, c.solidColor.g, c.solidColor.b}; };
  auto expected = [&](int i) {
    const Color8 c = color::cloudColor(f.f(i));
    return std::tuple{c.r, c.g, c.b};
  };
  CHECK(colorOf(frame.clouds[0]) == expected(2));
  CHECK(colorOf(frame.clouds[1]) == expected(3));
  CHECK(colorOf(frame.clouds[2]) == expected(1));
}
