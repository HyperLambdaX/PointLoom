// Workspace, navigation and loading through the Engine (SPEC 8.3, 8.4 for
// M2, SPEC 10 navigation and races, refresh and rewrite detection). Background jobs run on manual
// executors and time comes from a ManualClock, so every race is replayed
// deterministically.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

#include "facade/EngineImpl.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "support/ManualExecutor.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::test;

namespace fs = std::filesystem;

namespace {

/// Writes an x y z intensity cloud of `points` records around `base`.
void writeCloud(const fs::path& path, uint64_t points, Vec3d base = {}, io::PcdDataFormat format = io::PcdDataFormat::Binary) {
  fs::create_directories(path.parent_path());
  PcdSpec spec;
  spec.format = format;
  spec.width = points;
  spec.fields = {{"x", 'F', 8, 1}, {"y", 'F', 8, 1}, {"z", 'F', 8, 1}, {"intensity", 'F', 4, 1}};
  ReferenceCloud ref;
  ref.base = base;
  writePcd(path, spec, ref.valueFn(spec));
}

/// The tests in this file check the request path (debounce, races, refresh,
/// change detection) as M2 defined it, so by default they run without the
/// cache and prefetching, which would otherwise load neighbours on their own.
/// test_loading.cpp covers the cache, prefetching and the memory budget.
enum class Cache : uint8_t { Off, On };

struct Fixture {
  ManualClock clock{1000.0};
  HeapAllocator heap;
  ManualExecutor io;
  ManualExecutor decode;
  TempDir dir;
  std::unique_ptr<Engine> engine;

  explicit Fixture(Cache cache = Cache::Off) {
    EngineConfig config;
    config.physicalMemoryBytes = 16ull << 30;
    config.allocator = &heap;
    config.clock = &clock;
    config.ioExecutor = &io;
    config.decodeExecutor = &decode;
    engine = makeEngine(config);
    engine->setViewport(1600, 1000, 2.0f);
    engine->debugSetCacheEnabled(cache == Cache::On);
  }
  ~Fixture() {
    if (engine) engine->shutdown();
  }

  Engine::Impl& impl() { return engineImpl(*engine); }
  fs::path file(const std::string& name) const { return dir.path() / name; }

  /// Runs every background job and processes every event until nothing moves.
  void pump() {
    for (int i = 0; i < 200; ++i) {
      const size_t ran = io.runAll() + decode.runAll();
      engine->processPendingEvents();
      if (ran == 0 && impl().queuedEventCount() == 0 && io.pending() == 0 && decode.pending() == 0) return;
    }
    FAIL("pump did not settle");
  }

  /// Processes queued events without running background jobs.
  void process() {
    for (int i = 0; i < 50 && impl().queuedEventCount() > 0; ++i) engine->processPendingEvents();
  }

  FileId idOf(const std::string& relativePath) const { return engineImplConst().workspace().idForRelativePath(relativePath); }
  const Engine::Impl& engineImplConst() const { return engineImpl(*engine); }

  std::vector<std::string> rowNames() {
    std::vector<std::string> names;
    for (const FileRow& r : engine->fileRows()) names.push_back(r.subfolder.empty() ? r.name : r.subfolder + "/" + r.name);
    return names;
  }

  UiSnapshot snap() { return engine->snapshot(); }
  FileId displayed() { return snap().hud.displayed; }
  uint64_t displayedPoints() { return snap().hud.loadedPointCount; }

  bool press(Key key, uint32_t modifiers = 0, Focus focus = Focus::List) {
    KeyEvent e;
    e.key = key;
    e.modifiers = modifiers;
    return engine->handleKey(e, focus);
  }
};

}  // namespace

TEST_CASE("Opening a folder scans it, lists the files and shows the first one", "[navigation][open]") {
  Fixture f;
  writeCloud(f.file("T10.pcd"), 100);
  writeCloud(f.file("T2.pcd"), 200);
  writeCloud(f.file("sub/x.pcd"), 300);
  test::writeBytes(f.file("readme.txt"), "not a cloud");

  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  UiSnapshot s = f.snap();
  CHECK(s.workspaceKind == WorkspaceKind::Folder);
  CHECK(s.scanning);
  CHECK(f.engine->fileRows().empty());

  f.pump();
  s = f.snap();
  CHECK_FALSE(s.scanning);
  CHECK(s.totalFiles == 3);
  CHECK(s.matchingFiles == 3);
  // Natural order, ASCII case-insensitive: "sub" < "T2" < "T10".
  CHECK(f.rowNames() == std::vector<std::string>{"sub/x.pcd", "T2.pcd", "T10.pcd"});
  // The first file of the navigation list is shown once the listing is complete.
  CHECK(s.hud.selected == f.idOf("sub/x.pcd"));
  CHECK(s.hud.displayed == f.idOf("sub/x.pcd"));
  CHECK(s.hud.loadedPointCount == 300);
  CHECK(s.hud.index == 1);
  CHECK(s.hud.total == 3);
  CHECK(s.hud.status == LoadStatus::Idle);
  CHECK(s.hasData);
  const std::vector<FileRow> rows = f.engine->fileRows();
  CHECK(rows[0].state == RowState::Ready);
  CHECK_FALSE(rows[0].visible);  // single mode: no display toggles
  CHECK(rows[0].subfolder == "sub");
  CHECK(rows[1].state == RowState::Unloaded);
  CHECK(rows[2].pointCount == 100);  // from the header, read during the scan
  CHECK(rows[1].fileBytes > 0);
}

TEST_CASE("Open results", "[navigation][open]") {
  Fixture f;
  writeCloud(f.file("a.pcd"), 10);
  CHECK(f.engine->openFolder(f.file("missing").c_str()) == OpenResult::NotFound);
  CHECK(f.engine->openFolder(f.file("a.pcd").c_str()) == OpenResult::NotAFolder);
  CHECK(f.engine->openFile(f.file("missing.pcd").c_str()) == OpenResult::NotFound);
  CHECK(f.engine->openFile(f.dir.path().c_str()) == OpenResult::NotAFile);
  CHECK(f.engine->openFile("") == OpenResult::Failed);
  CHECK(f.snap().workspaceKind == WorkspaceKind::None);  // nothing was replaced

  REQUIRE(f.engine->openFile(f.file("a.pcd").c_str()) == OpenResult::Opened);
  f.pump();
  const UiSnapshot s = f.snap();
  CHECK(s.workspaceKind == WorkspaceKind::SingleFile);
  CHECK(s.workspaceName == "a.pcd");
  CHECK(s.canBrowseEnclosingFolder);
  CHECK(s.hud.loadedPointCount == 10);
}

TEST_CASE("Switching files: leading-edge debounce, ends stop, final display matches the selection",
          "[navigation][debounce]") {
  Fixture f;
  for (int i = 1; i <= 6; ++i) writeCloud(f.file("f" + std::to_string(i) + ".pcd"), 100 + static_cast<uint64_t>(i));
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.displayed() == f.idOf("f1.pcd"));

  SECTION("a single switch loads at once") {
    f.clock.advance(1.0);
    REQUIRE(f.press(Key::Down));
    CHECK(f.snap().hud.requested == f.idOf("f2.pcd"));
    CHECK(f.decode.pending() == 1);  // decode submitted immediately (header known from the scan)
    f.pump();
    CHECK(f.displayed() == f.idOf("f2.pcd"));
    CHECK(f.displayedPoints() == 102);
  }
  SECTION("quick repeated switches load only the last file, 80 ms after the switching stops") {
    f.clock.advance(1.0);
    f.engine->processPendingEvents();  // due timers (the pivot marker starts fading)
    REQUIRE(f.press(Key::Down));  // f2: loads at once (leading edge)
    f.clock.advance(0.03);
    REQUIRE(f.press(Key::Down));  // f3: within 80 ms, debounced; f2's job is cancelled
    f.clock.advance(0.03);
    REQUIRE(f.press(Key::Down));  // f4
    CHECK(f.snap().hud.selected == f.idOf("f4.pcd"));
    CHECK(f.snap().hud.displayed == f.idOf("f1.pcd"));  // still showing the old file
    CHECK(f.snap().hud.status == LoadStatus::Loading);
    CHECK(f.engine->nextDeadline() == Catch::Approx(0.08));

    f.decode.runAll();  // f2's cancelled decode ends; nothing else was started
    f.process();
    CHECK(f.decode.pending() == 0);
    CHECK(f.displayed() == f.idOf("f1.pcd"));

    f.clock.advance(0.079);
    f.engine->processPendingEvents();
    CHECK(f.decode.pending() == 0);  // not yet
    f.clock.advance(0.002);
    f.engine->processPendingEvents();  // the debounce fires
    CHECK(f.decode.pending() == 1);
    f.pump();
    CHECK(f.displayed() == f.idOf("f4.pcd"));
    CHECK(f.displayedPoints() == 104);
    CHECK(f.snap().hud.status == LoadStatus::Idle);
  }
  SECTION("the first switch right after the folder opened is not delayed") {
    REQUIRE(f.press(Key::Down));  // same clock time as the automatic selection
    CHECK(f.decode.pending() == 1);
    f.pump();
    CHECK(f.displayed() == f.idOf("f2.pcd"));
  }
  SECTION("the ends of the list stop the navigation") {
    f.clock.advance(1.0);
    CHECK(f.press(Key::Up));  // already first: handled, nothing happens
    CHECK(f.snap().hud.selected == f.idOf("f1.pcd"));
    CHECK(f.decode.pending() == 0);
    for (int i = 0; i < 10; ++i) {
      f.clock.advance(0.2);
      f.press(Key::Down);
      f.pump();
    }
    CHECK(f.displayed() == f.idOf("f6.pcd"));
  }
  SECTION("held ↓ repeats; ⌘↓ navigates and keeps the view") {
    f.clock.advance(1.0);
    KeyEvent held;
    held.key = Key::Down;
    held.repeat = true;
    CHECK(f.engine->handleKey(held, Focus::List));
    f.pump();
    CHECK(f.displayed() == f.idOf("f2.pcd"));
    f.clock.advance(1.0);
    CHECK(f.press(Key::Down, static_cast<uint32_t>(Modifier::Primary)));
    f.pump();
    CHECK(f.displayed() == f.idOf("f3.pcd"));
  }
}

TEST_CASE("A new request does not wait for the one it replaced; the replaced one returns its memory",
          "[navigation][loading]") {
  Fixture f;
  for (int i = 1; i <= 4; ++i) writeCloud(f.file("f" + std::to_string(i) + ".pcd"), 1000);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.heap.liveCount() == 2);  // positions + intensity of the shown cloud

  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("f2.pcd"), false);
  REQUIRE(f.decode.pending() == 1);
  CHECK(f.heap.liveCount() == 4);  // shown + requested
  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("f3.pcd"), false);  // f2 is cancelled; f3 starts at once (SPEC 8.4)
  CHECK(f.decode.pending() == 2);
  CHECK(f.heap.liveCount() == 6);
  CHECK(f.impl().loadInFlight());
  CHECK(f.impl().loadStateOf(f.idOf("f2.pcd")) == LoadState::Cancelled);
  CHECK(f.impl().loadStateOf(f.idOf("f3.pcd")) == LoadState::Decoding);

  f.decode.runNext();  // f2's job ends (cancelled) and returns its memory
  f.process();
  CHECK(f.heap.liveCount() == 4);
  f.pump();
  CHECK(f.displayed() == f.idOf("f3.pcd"));
  CHECK(f.heap.liveCount() == 2);  // without the cache the old cloud is released
}

TEST_CASE("Stale results are dropped: new workspace, new request, changed file", "[navigation][race]") {
  Fixture f;
  writeCloud(f.file("a/1.pcd"), 50);
  writeCloud(f.file("a/2.pcd"), 60);
  writeCloud(f.file("b/9.pcd"), 90);

  SECTION("a result from the previous workspace is never shown") {
    REQUIRE(f.engine->openFolder((f.dir.path() / "a").c_str()) == OpenResult::Opened);
    f.io.runAll();
    f.process();          // listing + headers; 1.pcd is selected and its header phase queued
    f.io.runAll();
    f.process();          // its decode is submitted but not run
    REQUIRE(f.decode.pending() == 1);
    REQUIRE(f.engine->openFolder((f.dir.path() / "b").c_str()) == OpenResult::Opened);
    f.decode.runAll();    // the old decode ends, cancelled
    f.pump();
    CHECK(f.rowNames() == std::vector<std::string>{"9.pcd"});
    CHECK(f.displayedPoints() == 90);
    CHECK(f.heap.liveCount() == 2);
  }
  SECTION("a decode that finishes after the user moved on is released") {
    REQUIRE(f.engine->openFolder((f.dir.path() / "a").c_str()) == OpenResult::Opened);
    f.pump();
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("2.pcd"), false);
    REQUIRE(f.decode.pending() == 1);
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("1.pcd"), false);  // back to the file on screen: nothing to load
    CHECK(f.snap().hud.requested == 0);
    f.pump();
    CHECK(f.displayed() == f.idOf("1.pcd"));
    CHECK(f.heap.liveCount() == 2);
  }
  SECTION("a file rewritten between the scan and the decode is read again") {
    REQUIRE(f.engine->openFolder((f.dir.path() / "a").c_str()) == OpenResult::Opened);
    f.pump();
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("2.pcd"), false);
    REQUIRE(f.decode.pending() == 1);
    writeCloud(f.file("a/2.pcd"), 77);  // new content after the header was read
    bumpModificationTime(f.file("a/2.pcd"));
    f.pump();  // stale → header again → decode again
    CHECK(f.displayed() == f.idOf("2.pcd"));
    CHECK(f.displayedPoints() == 77);
  }
}

TEST_CASE("Reload Folder adds new files, keeps ids and replaces a removed selection", "[navigation][refresh]") {
  Fixture f;
  writeCloud(f.file("1.pcd"), 10);
  writeCloud(f.file("2.pcd"), 20);
  writeCloud(f.file("3.pcd"), 30);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  const FileId one = f.idOf("1.pcd"), two = f.idOf("2.pcd"), three = f.idOf("3.pcd");
  f.clock.advance(1.0);
  f.engine->selectFile(two, false);
  f.pump();
  REQUIRE(f.displayed() == two);

  writeCloud(f.file("2b.pcd"), 25);  // new files written into the folder,
  writeCloud(f.file("0.pcd"), 5);    // one of them sorting before the selection
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.rowNames() == std::vector<std::string>{"0.pcd", "1.pcd", "2.pcd", "2b.pcd", "3.pcd"});
  CHECK(f.idOf("1.pcd") == one);
  CHECK(f.idOf("2.pcd") == two);
  CHECK(f.idOf("3.pcd") == three);
  CHECK(f.snap().hud.selected == two);  // the selection follows the FileId, not the row
  CHECK(f.snap().hud.index == 3);
  CHECK(f.displayed() == two);
  fs::remove(f.file("0.pcd"));

  fs::remove(f.file("2.pcd"));  // the shown file disappears: its neighbour is selected
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.rowNames() == std::vector<std::string>{"1.pcd", "2b.pcd", "3.pcd"});  // 0.pcd is gone too
  CHECK(f.snap().hud.selected == f.idOf("2b.pcd"));
  CHECK(f.displayedPoints() == 25);

  fs::remove(f.file("1.pcd"));
  fs::remove(f.file("2b.pcd"));
  fs::remove(f.file("3.pcd"));
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.engine->fileRows().empty());
  CHECK(f.snap().hud.selected == 0);
  CHECK_FALSE(f.snap().hasData);
  CHECK(f.heap.liveCount() == 0);
}

TEST_CASE("A file changed on disk shows its new content when selected again", "[navigation][refresh]") {
  Fixture f;
  writeCloud(f.file("a.pcd"), 40);
  writeCloud(f.file("b.pcd"), 50);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  const FileId a = f.idOf("a.pcd");
  REQUIRE(f.displayed() == a);

  SECTION("selecting the file on screen again") {
    writeCloud(f.file("a.pcd"), 44);
    bumpModificationTime(f.file("a.pcd"));
    f.clock.advance(1.0);
    f.engine->selectFile(a, false);  // stat in the background, then reload
    f.pump();
    CHECK(f.displayedPoints() == 44);
    CHECK(f.snap().hud.toast.kind == ToastKind::FileReloaded);
  }
  SECTION("switching away and back") {
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("b.pcd"), false);
    f.pump();
    writeCloud(f.file("a.pcd"), 45);
    bumpModificationTime(f.file("a.pcd"));
    f.clock.advance(1.0);
    f.engine->selectFile(a, false);
    f.pump();
    CHECK(f.displayed() == a);
    CHECK(f.displayedPoints() == 45);
  }
  SECTION("Reload Folder reloads the file on screen when it changed") {
    writeCloud(f.file("a.pcd"), 46);
    bumpModificationTime(f.file("a.pcd"));
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    CHECK(f.displayedPoints() == 46);
  }
  SECTION("an unchanged file is not reloaded") {
    f.clock.advance(1.0);
    f.engine->selectFile(a, false);
    f.io.runAll();
    f.process();
    CHECK(f.decode.pending() == 0);
    CHECK(f.snap().hud.requested == 0);
  }
}

TEST_CASE("A file that failed is retried only after it changed", "[navigation][failure]") {
  Fixture f;
  writeCloud(f.file("good.pcd"), 10);
  std::string broken = buildPcd([] {
    PcdSpec s;
    s.width = 50;
    s.fields = {{"x", 'F', 4, 1}, {"y", 'F', 4, 1}, {"z", 'F', 4, 1}};
    return s;
  }(), [](uint64_t, size_t, uint32_t) { return 1.0; });
  test::writeBytes(f.file("z_broken.pcd"), broken.substr(0, broken.size() - 7));  // truncated data
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  const FileId bad = f.idOf("z_broken.pcd");

  f.clock.advance(1.0);
  f.engine->selectFile(bad, false);
  f.pump();
  UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.hud.failure == FileError::Truncated);
  CHECK(s.hud.displayed == f.idOf("good.pcd"));  // the old cloud stays
  CHECK(f.engine->fileRows()[1].state == RowState::Failed);
  CHECK(f.engine->fileRows()[1].error == FileError::Truncated);

  SECTION("selected again after another file") {
    // Unchanged: the old error, no new decode.
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("good.pcd"), false);
    f.pump();
    f.clock.advance(1.0);
    f.engine->selectFile(bad, false);
    f.io.runAll();
    f.process();
    CHECK(f.decode.pending() == 0);
    CHECK(f.snap().hud.status == LoadStatus::Failed);

    // Fixed on disk: retried and shown.
    test::writeBytes(f.file("z_broken.pcd"), broken);
    bumpModificationTime(f.file("z_broken.pcd"));
    f.clock.advance(1.0);
    f.engine->selectFile(f.idOf("good.pcd"), false);
    f.pump();
    f.clock.advance(1.0);
    f.engine->selectFile(bad, false);
    f.pump();
    CHECK(f.displayed() == bad);
    CHECK(f.displayedPoints() == 50);
    CHECK(f.snap().hud.status == LoadStatus::Idle);
  }
  SECTION("selected again while it is still selected (a click on its row)") {
    f.clock.advance(1.0);
    f.engine->selectFile(bad, false);
    f.io.runAll();
    f.process();
    CHECK(f.decode.pending() == 0);
    CHECK(f.snap().hud.status == LoadStatus::Failed);
    CHECK(f.snap().hud.failure == FileError::Truncated);

    test::writeBytes(f.file("z_broken.pcd"), broken);
    bumpModificationTime(f.file("z_broken.pcd"));
    f.clock.advance(1.0);
    f.engine->selectFile(bad, false);
    f.pump();
    CHECK(f.displayed() == bad);
    CHECK(f.displayedPoints() == 50);
    CHECK(f.snap().hud.status == LoadStatus::Idle);
  }
}

TEST_CASE("Selecting the selected file again is not a switch", "[navigation][refresh]") {
  // A click on the row that is already selected (SPEC 8.3).
  Fixture f;
  writeCloud(f.file("a.pcd"), 40);
  writeCloud(f.file("b.pcd"), 50);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  const FileId a = f.idOf("a.pcd");
  const FileId b = f.idOf("b.pcd");
  REQUIRE(f.displayed() == a);

  SECTION("the next switch is not debounced by it") {
    f.clock.advance(1.0);
    f.engine->selectFile(a, false);
    f.clock.advance(0.01);  // well inside the 80 ms debounce window
    f.engine->selectFile(b, false);
    CHECK(f.decode.pending() == 1);  // loading at once
    f.pump();
    CHECK(f.displayed() == b);
  }
  SECTION("a reload in progress is not restarted") {
    writeCloud(f.file("a.pcd"), 44);
    bumpModificationTime(f.file("a.pcd"));
    f.clock.advance(1.0);
    f.engine->selectFile(a, false);
    f.io.runAll();  // the stat
    f.process();    // changed on disk: reload
    REQUIRE(f.snap().hud.requested == a);
    f.engine->selectFile(a, true);  // clicked again (a double-click) while it reloads
    CHECK(f.snap().hud.requested == a);
    f.pump();
    CHECK(f.displayedPoints() == 44);
  }
  SECTION("a cancelled load starts again") {
    f.clock.advance(1.0);
    f.engine->selectFile(b, false);
    REQUIRE(f.press(Key::Escape));
    f.pump();
    REQUIRE(f.snap().hud.status == LoadStatus::Cancelled);
    f.clock.advance(1.0);
    f.engine->selectFile(b, false);
    CHECK(f.snap().hud.requested == b);
    f.pump();
    CHECK(f.displayed() == b);
    CHECK(f.snap().hud.status == LoadStatus::Idle);
  }
}

TEST_CASE("Search keeps the selection when it still matches, else selects the first result", "[navigation][search]") {
  Fixture f;
  writeCloud(f.file("raw_1.pcd"), 10);
  writeCloud(f.file("wire_result.pcd"), 20);
  writeCloud(f.file("tower_result.pcd"), 30);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.displayed() == f.idOf("raw_1.pcd"));

  f.clock.advance(1.0);
  f.engine->setQuery("result");
  CHECK(f.rowNames() == std::vector<std::string>{"tower_result.pcd", "wire_result.pcd"});
  CHECK(f.snap().hud.selected == f.idOf("tower_result.pcd"));
  f.pump();
  CHECK(f.displayedPoints() == 30);
  const std::vector<FileRow> rows = f.engine->fileRows();
  REQUIRE(rows[0].matches.size() == 1);
  CHECK((rows[0].matches[0].begin == 6 && rows[0].matches[0].end == 12));

  f.clock.advance(1.0);
  f.engine->setQuery("RESULT tower");  // still matches: no switch
  CHECK(f.snap().hud.selected == f.idOf("tower_result.pcd"));
  CHECK(f.decode.pending() == 0);
  CHECK(f.snap().matchingFiles == 1);
  CHECK(f.snap().totalFiles == 3);

  f.engine->setQuery("nothing matches this");
  CHECK(f.engine->fileRows().empty());
  CHECK(f.displayed() == f.idOf("tower_result.pcd"));  // the viewport keeps its cloud
  f.engine->setQuery("");
  CHECK(f.rowNames().size() == 3);
}

TEST_CASE("Browse Enclosing Folder keeps the file selected and on screen", "[navigation][open]") {
  Fixture f;
  writeCloud(f.file("a.pcd"), 10);
  writeCloud(f.file("b.pcd"), 20);
  writeCloud(f.file("sub/c.pcd"), 30);
  REQUIRE(f.engine->openFile(f.file("b.pcd").c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.displayedPoints() == 20);
  const Vec3d eye = f.impl().camera().eyeWorld;

  CHECK(f.press(Key::Up, static_cast<uint32_t>(Modifier::Primary) | static_cast<uint32_t>(Modifier::Shift)));
  f.pump();
  const UiSnapshot s = f.snap();
  CHECK(s.workspaceKind == WorkspaceKind::Folder);
  CHECK_FALSE(s.canBrowseEnclosingFolder);
  CHECK(f.rowNames() == std::vector<std::string>{"a.pcd", "b.pcd", "sub/c.pcd"});
  CHECK(s.hud.selected == f.idOf("b.pcd"));
  CHECK(s.hud.displayed == f.idOf("b.pcd"));
  CHECK(f.impl().camera().eyeWorld.x == eye.x);  // no reload, no camera change
  CHECK(f.heap.liveCount() == 2);
  // ⇧⌘↑ in folder mode does nothing and is not swallowed.
  CHECK_FALSE(f.press(Key::Up, static_cast<uint32_t>(Modifier::Primary) | static_cast<uint32_t>(Modifier::Shift)));
}

TEST_CASE("Keys: F and R work, text fields get nothing, later keys pass through", "[navigation][keys]") {
  Fixture f;
  writeCloud(f.file("near.pcd"), 100, {500000.0, 3500000.0, 50.0});
  writeCloud(f.file("zfar.pcd"), 100, {501000.0, 3502000.0, 50.0});  // another area
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();

  // The first file of the workspace gets Reset View; with Keep View the next
  // one keeps the view (the Smart policy has its own tests).
  f.engine->setSwitchPolicy(SwitchPolicy::KeepView);
  const CameraState before = f.impl().camera();
  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("zfar.pcd"), false);
  f.pump();
  const CameraState kept = f.impl().camera();
  CHECK(kept.eyeWorld.x == before.eyeWorld.x);
  CHECK(kept.eyeWorld.y == before.eyeWorld.y);
  CHECK(kept.pivotSource == PivotSource::ActiveCenter);
  CHECK(std::fabs(kept.pivotWorld.x - 501000.0) < 100.0);  // the pivot moved to the new cloud

  // F frames the new cloud, R resets the view onto it.
  CHECK(f.press(Key::F, 0, Focus::Viewport));
  const Vec3d framed = f.impl().camera().eyeWorld;
  CHECK(std::fabs(framed.x - 501000.0) < 1000.0);
  CHECK(f.press(Key::R, 0, Focus::Viewport));
  CHECK(std::fabs(f.impl().camera().eyeWorld.y - 3502000.0) < 1000.0);

  // Double-click frames too.
  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("near.pcd"), true);
  f.pump();
  CHECK(std::fabs(f.impl().camera().eyeWorld.x - 500000.0) < 1000.0);

  // Typing in the search field never triggers anything.
  for (Key key : {Key::Down, Key::F, Key::R, Key::H, Key::Digit1, Key::Escape}) CHECK_FALSE(f.press(key, 0, Focus::TextField));
  // M3's keys are handled, and the overlay mode's O (M5) toggles the mode.
  CHECK(f.press(Key::Digit2));
  CHECK(f.press(Key::Left));
  KeyEvent leftUp;
  leftUp.key = Key::Left;
  leftUp.down = false;
  CHECK(f.engine->handleKey(leftUp, Focus::List));
  CHECK(f.press(Key::O));
  CHECK(f.snap().mode == DisplayMode::Overlay);
  CHECK(f.press(Key::O));
  CHECK(f.snap().mode == DisplayMode::Single);
  // H toggles the HUD.
  CHECK(f.press(Key::H));
  CHECK_FALSE(f.snap().hudVisible);
  // Esc with nothing to cancel passes through.
  CHECK_FALSE(f.press(Key::Escape));
}

TEST_CASE("Esc cancels the current load and keeps the old cloud", "[navigation][cancel]") {
  Fixture f;
  writeCloud(f.file("1.pcd"), 10);
  writeCloud(f.file("2.pcd"), 20);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("2.pcd"), false);
  REQUIRE(f.decode.pending() == 1);
  const uint64_t request = f.impl().viewRequestId();
  CHECK(f.press(Key::Escape));
  CHECK(f.impl().viewRequestId() > request);
  UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Cancelled);
  CHECK(s.hud.requested == 0);
  f.pump();  // the cancelled decode ends; its memory is returned
  s = f.snap();
  CHECK(s.hud.displayed == f.idOf("1.pcd"));
  CHECK(s.hud.selected == f.idOf("2.pcd"));
  CHECK(f.heap.liveCount() == 2);
  // SPEC 8.4: the old cloud stays dimmed; the screen does not show the selected file.
  CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).dimmed);
  // Selecting the shown file again brings it back to full brightness.
  f.engine->selectFile(f.idOf("1.pcd"), false);
  CHECK_FALSE(buildRenderSnapshot(*f.engine).clouds.at(0).dimmed);
}

TEST_CASE("Reload Folder can take over an unfinished initial scan", "[navigation][refresh]") {
  Fixture f;
  writeCloud(f.file("one.pcd"), 10);
  writeCloud(f.file("two.pcd"), 20);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  SECTION("before the listing") {
    REQUIRE(f.engine->fileRows().empty());
  }
  SECTION("with the first header batch pending") {
    REQUIRE(f.io.runNext());
    f.process();
    REQUIRE(f.io.pending() > 0);
  }
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK_FALSE(f.snap().scanning);
  REQUIRE(f.engine->fileRows().size() == 2);
  CHECK(f.engine->fileRows().back().pointCount == 20);
  CHECK(f.snap().hud.displayedName == "one.pcd");
}

TEST_CASE("A new workspace starts with an unfiltered listing", "[navigation][search]") {
  Fixture f;
  writeCloud(f.file("a/one.pcd"), 10);
  writeCloud(f.file("b/two.pcd"), 20);
  REQUIRE(f.engine->openFolder(f.file("a").c_str()) == OpenResult::Opened);
  f.pump();
  f.engine->setQuery("one");
  REQUIRE(f.engine->openFolder(f.file("b").c_str()) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().matchingFiles == 1);
  CHECK(f.snap().hud.displayedName == "two.pcd");
}

TEST_CASE("Refresh replaces the only file or identifies the dimmed fallback", "[navigation][refresh]") {
  Fixture f;
  writeCloud(f.file("a.pcd"), 10);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  fs::rename(f.file("a.pcd"), f.file("b.pcd"));
  SECTION("renamed file") {
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    CHECK(f.snap().hud.displayedName == "b.pcd");
  }
  SECTION("replacement fails to load") {
    fs::resize_file(f.file("b.pcd"), 10);
    f.engine->perform(Action::ReloadFolder);
    f.pump();
    const HudInfo hud = f.snap().hud;
    CHECK(hud.status == LoadStatus::Failed);
    CHECK(hud.selectedName == "b.pcd");
    CHECK(hud.displayedName == "a.pcd");
    CHECK(hud.displayedRemoved);
    CHECK(buildRenderSnapshot(*f.engine).clouds.at(0).dimmed);
  }
}

TEST_CASE("Reload Folder in single-file mode notices deletion and recreation", "[navigation][refresh]") {
  Fixture f;
  writeCloud(f.file("only.pcd"), 10);
  REQUIRE(f.engine->openFile(f.file("only.pcd").c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.displayedPoints() == 10);
  const FileId original = f.displayed();
  fs::remove(f.file("only.pcd"));
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.engine->fileRows().empty());
  CHECK_FALSE(f.snap().hasData);
  CHECK(f.heap.liveCount() == 0);
  writeCloud(f.file("only.pcd"), 20);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.displayed() == original);
  CHECK(f.displayedPoints() == 20);
  f.engine->perform(Action::BrowseEnclosingFolder);
  f.pump();
  CHECK(f.snap().workspaceKind == WorkspaceKind::Folder);
  CHECK(f.displayedPoints() == 20);
}

TEST_CASE("Shutting down with background work pending leaks nothing", "[navigation][lifecycle]") {
  Fixture f;
  writeCloud(f.file("1.pcd"), 10);
  writeCloud(f.file("2.pcd"), 20);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.clock.advance(1.0);
  f.engine->selectFile(f.idOf("2.pcd"), false);
  REQUIRE(f.decode.pending() == 1);
  f.engine->shutdown();
  CHECK(f.heap.liveCount() == 0);
}

TEST_CASE("Engine addFile appends without clearing workspace and viewport drop enters Overlay with outside-view toast",
          "[navigation][workspace]") {
  Fixture f;
  TempDir resDir;
  writeCloud(f.file("001.pcd"), 32, Vec3d{0.0, 0.0, 0.0});
  const fs::path wireNear = resDir.path() / "001_wire.pcd";
  const fs::path wireFar = resDir.path() / "001_far.pcd";
  writeCloud(wireNear, 32, Vec3d{0.0, 0.0, 0.0});
  writeCloud(wireFar, 32, Vec3d{50000.0, 50000.0, 0.0});

  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  REQUIRE(f.snap().totalFiles == 1);
  REQUIRE(f.snap().mode == DisplayMode::Single);
  const auto eyeBefore = f.impl().camera().eyeWorld;

  // Sidebar addFile appends to Added Files without clearing Raw or entering Overlay.
  REQUIRE(f.engine->addFile(wireNear.c_str(), false) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().totalFiles == 2);
  CHECK(f.snap().mode == DisplayMode::Single);
  const auto eyeAfterSidebar = f.impl().camera().eyeWorld;
  CHECK(eyeAfterSidebar.x == eyeBefore.x);
  CHECK(eyeAfterSidebar.y == eyeBefore.y);
  CHECK(eyeAfterSidebar.z == eyeBefore.z);

  // Viewport drop of a far cloud enters Overlay, preserves camera, and raises AddedOutsideView toast.
  REQUIRE(f.engine->addFile(wireFar.c_str(), true) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().totalFiles == 3);
  CHECK(f.snap().mode == DisplayMode::Overlay);
  const auto eyeAfterViewport = f.impl().camera().eyeWorld;
  CHECK(eyeAfterViewport.x == eyeBefore.x);
  CHECK(eyeAfterViewport.y == eyeBefore.y);
  CHECK(eyeAfterViewport.z == eyeBefore.z);
  CHECK(f.snap().hud.toast.kind == ToastKind::AddedOutsideView);

  // addFolder adds a second watched folder root.
  REQUIRE(f.engine->addFolder(resDir.path().c_str(), false) == OpenResult::Opened);
  f.pump();
  CHECK(f.snap().watchedFolders.size() == 2);

  // removeFile removes only the workspace reference, never touching the file on disk.
  const auto rows = f.engine->fileRows();
  REQUIRE(!rows.empty());
  f.engine->removeFile(rows.back().id);
  CHECK(fs::exists(wireFar));

  // clearWorkspace resets back to empty state.
  f.engine->clearWorkspace();
  CHECK(f.snap().workspaceKind == WorkspaceKind::None);
  CHECK(f.snap().totalFiles == 0);
}
