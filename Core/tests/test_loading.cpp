// Loading in M4 (SPEC 8.4, SPEC 10 memory budget, navigation and races, stress tests): the
// load state machine, the cache, prefetching, the peak memory budget,
// subsets, memory pressure, right-sized buffers, progress and the point
// budget. Background jobs run on manual executors, time on a ManualClock.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <set>
#include <string>

#include "facade/EngineImpl.hpp"
#include "loading/CloudCache.hpp"
#include "loading/MemoryLedger.hpp"
#include "render/PickSelection.hpp"
#include "render/PointBudget.hpp"
#include "support/ViewFixture.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

namespace {

const Vec3d kHere{500000.0, 3500000.0, 50.0};

/// `files` clouds f1 ... fN next to each other, `points` points each, with intensity.
struct LoadFixture : ViewFixture {
  explicit LoadFixture(int files = 6, int points = 1000) {
    for (int i = 1; i <= files; ++i) write(i, points);
  }
  void write(int i, int points, Vec3d offset = {}) {
    const int columns = 40;
    const int rows = (points + columns - 1) / columns;
    std::vector<TestPoint> cloud = gridCloud(kHere + offset + Vec3d{static_cast<double>(i), 0.0, 0.0}, columns, rows, 0.5);
    cloud.resize(static_cast<size_t>(points));
    writeTestCloud(file(name(i)), cloud, TestCloudFields{true, false, false});
  }
  static std::string name(int i) { return "f" + std::to_string(i) + ".pcd"; }
  FileId f(int i) { return idOf(name(i)); }

  std::set<FileId> cached() {
    std::set<FileId> ids;
    for (const auto& [id, entry] : impl().cache().entries()) ids.insert(id);
    return ids;
  }
  std::set<FileId> ids(std::initializer_list<int> files) {
    std::set<FileId> out;
    for (int i : files) out.insert(f(i));
    return out;
  }
  const LoadJob* jobFor(FileId file) {
    for (const auto& job : impl().jobs()) {
      if (!job->cancelled && job->file == file) return job.get();
    }
    return nullptr;
  }
  /// Estimated decode peak of a file (what a load reserves).
  uint64_t peakOf(const std::string& relativePath, uint64_t maxPoints = std::numeric_limits<uint64_t>::max()) {
    io::CloudHeader h;
    REQUIRE(io::readCloudHeader(file(relativePath), h).ok());
    return io::estimateDecodePeakBytes(h, io::planDecode(h, maxPoints));
  }
  void process() {
    for (int i = 0; i < 50 && impl().queuedEventCount() > 0; ++i) engine->processPendingEvents();
  }
  void requireWithinBudget() {
    INFO("committed " << impl().ledger().committedBytes() << " budget " << impl().ledger().budget());
    REQUIRE(impl().ledger().committedBytes() <= impl().ledger().budget());
  }
};

/// A GPU allocator whose publishes complete only when the test says so, to
/// observe the "publishing" state (SPEC 8.4: kept even when it is instant).
class DeferredPublishAllocator final : public GpuAllocator {
 public:
  Allocation allocate(size_t bytes, AllocationKind kind) override { return heap.allocate(bytes, kind); }
  void publish(AllocationId id) override { pending.push_back(id); }
  void release(AllocationId id) override { heap.release(id); }
  MemoryModel memoryModel() const noexcept override { return MemoryModel::Unified; }
  void setEventSink(BackendEventSink* s) noexcept override {
    sink = s;
    heap.setEventSink(s);
  }
  void completePublishes() {
    for (AllocationId id : pending) {
      if (sink != nullptr && heap.data(id) != nullptr) sink->allocationPublished(id);
    }
    pending.clear();
  }

  HeapAllocator heap;
  BackendEventSink* sink = nullptr;
  std::vector<AllocationId> pending;
};

}  // namespace

// ---- Pure rules -------------------------------------------------------------------------------

TEST_CASE("the memory ledger counts allocations until they are freed, plus charges and reservations",
          "[loading][memory]") {
  loading::MemoryLedger m;
  m.setBudget(1000);
  m.allocated(1, 100);
  m.allocated(2, 50);
  m.charge(7, 10);
  m.reserve(9, 200);
  CHECK(m.usedBytes() == 160);
  CHECK(m.committedBytes() == 360);
  m.releasing(1);  // the GPU may still draw with it: still counted (SPEC 8.4)
  CHECK(m.liveBytes() == 50);
  CHECK(m.releasingBytes() == 100);
  CHECK(m.usedBytes() == 160);
  CHECK(m.bytesOf(1) == 100);
  m.freed(1);
  CHECK(m.usedBytes() == 60);
  m.unreserve(9);
  m.discharge(7);
  CHECK(m.committedBytes() == 50);
  CHECK(m.liveIds() == std::vector<AllocationId>{2});
}

TEST_CASE("eviction order: outside the prefetch window least recently used first, then -2, +2, -1, +1",
          "[loading][cache]") {
  // A, B outside the window (B used longer ago); C = +1, D = -1, E = +2, F = -2.
  const std::vector<loading::EvictionCandidate> candidates = {
      {1, 10, 5.0, -1}, {2, 10, 1.0, -1}, {3, 10, 0.0, 0}, {4, 10, 0.0, 1}, {5, 10, 0.0, 2}, {6, 10, 0.0, 3}};
  SECTION("a request may evict everything, in this order") {
    const loading::EvictionPlan p = loading::planEviction(candidates, 60, -1);
    CHECK(p.enough);
    CHECK(p.victims == std::vector<FileId>{2, 1, 6, 5, 4, 3});
  }
  SECTION("only as much as needed") {
    const loading::EvictionPlan p = loading::planEviction(candidates, 25, -1);
    CHECK(p.victims == std::vector<FileId>{2, 1, 6});
    CHECK(p.bytes == 30);
  }
  SECTION("a prefetch of -1 never evicts +1 or -1") {
    const loading::EvictionPlan p = loading::planEviction(candidates, 100, 1);
    CHECK_FALSE(p.enough);
    CHECK(p.victims == std::vector<FileId>{2, 1, 6, 5});
  }
  SECTION("nothing needed, nothing evicted") {
    const loading::EvictionPlan p = loading::planEviction(candidates, 0, -1);
    CHECK(p.enough);
    CHECK(p.victims.empty());
  }
}

TEST_CASE("prefetch order: +1, -1, +2, -2 in the direction of the last move; the ends stop", "[loading][prefetch]") {
  const std::vector<FileId> nav = {1, 2, 3, 4, 5, 6};
  CHECK(loading::prefetchOrder(nav, 3, +1) == std::vector<FileId>{4, 2, 5, 1});
  CHECK(loading::prefetchOrder(nav, 3, -1) == std::vector<FileId>{2, 4, 1, 5});
  CHECK(loading::prefetchOrder(nav, 1, +1) == std::vector<FileId>{2, 3});
  CHECK(loading::prefetchOrder(nav, 6, +1) == std::vector<FileId>{5, 4});
  CHECK(loading::prefetchOrder(nav, 9, +1).empty());  // not in the (filtered) list
}

TEST_CASE("point budget shares are proportional to the loaded points", "[loading][budget]") {
  CHECK(render::pointBudgetShares({10'000'000}, 3'000'000) == std::vector<uint64_t>{3'000'000});
  CHECK(render::pointBudgetShares({2'000'000, 1'000'000}, 3'000'000) == std::vector<uint64_t>{2'000'000, 1'000'000});
  CHECK(render::pointBudgetShares({6'000'000, 2'000'000}, 4'000'000) == std::vector<uint64_t>{3'000'000, 1'000'000});
}

TEST_CASE("an automatic pick looks at the centre 15 x 15 first, then the whole 61 x 61 window", "[loading][pick]") {
  // A 61 x 61 window around (100, 100). A: (+6, +6), distance 8.5, inside the
  // 15 x 15 centre. B: (+8, 0), distance 8, nearer but outside it.
  const uint32_t w = 61;
  std::vector<uint32_t> ids(w * w, 0);
  auto put = [&](int dx, int dy, uint32_t id) { ids[static_cast<size_t>((30 + dy) * 61 + (30 + dx))] = id; };
  auto depth = [](uint32_t) { return 1.0; };
  put(6, 6, 1);
  put(8, 0, 2);
  auto hit = render::selectPickHitInnerFirst(ids, 70, 70, w, w, 100, 100, 15, depth);
  REQUIRE(hit);
  CHECK(hit->id == 1);  // level 1 wins although B is nearer
  put(6, 6, 0);
  hit = render::selectPickHitInnerFirst(ids, 70, 70, w, w, 100, 100, 15, depth);
  REQUIRE(hit);
  CHECK(hit->id == 2);  // level 2
  put(8, 0, 0);
  put(-29, 30, 3);  // a corner of the wide window
  hit = render::selectPickHitInnerFirst(ids, 70, 70, w, w, 100, 100, 15, depth);
  REQUIRE(hit);
  CHECK(hit->id == 3);
}

// ---- Cache and prefetch -------------------------------------------------------------------------

TEST_CASE("once a file is on screen its neighbours are prefetched one at a time, best first",
          "[loading][prefetch]") {
  LoadFixture f(6);
  f.openFolder();
  // From f1 (moving down): +1 f2, +2 f3; nothing above.
  CHECK(f.cached() == f.ids({2, 3}));
  const std::vector<FileRow> rows = f.engine->fileRows();
  CHECK(rows[1].state == RowState::Ready);  // prefetched quietly: no spinner (SPEC 9.4)
  CHECK(rows[3].state == RowState::Unloaded);
  CHECK(f.impl().loadStateOf(f.f(2)) == LoadState::Ready);

  // ↓ to f2: from the cache, shown at once.
  f.clock.advance(1.0);
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));
  CHECK(f.snap().hud.displayed == f.f(2));
  CHECK(f.snap().hud.status == LoadStatus::Idle);
  // Then the next neighbour (+1 f3 and -1 f1 are cached): +2 f4, alone.
  REQUIRE(f.decode.pending() == 1);
  const LoadJob* job = f.jobFor(f.f(4));
  REQUIRE(job != nullptr);
  CHECK(job->role == LoadJob::Role::Prefetch);
  CHECK(job->rank == 2);
  f.pump();
  CHECK(f.cached() == f.ids({1, 3, 4}));
  CHECK_FALSE(f.impl().loadInFlight());

  // ↑ back to f1: the order turns around (-1 above is the "+1" now).
  f.clock.advance(1.0);
  REQUIRE(f.key(Key::Up, true, 0, Focus::List));
  CHECK(f.snap().hud.displayed == f.f(1));
  CHECK(f.decode.pending() == 0);  // f2 and f3 are cached already
  CHECK(f.cached() == f.ids({2, 3, 4}));
}

TEST_CASE("a request takes over the prefetch of its file; an outdated request becomes a prefetch",
          "[loading][prefetch][race]") {
  LoadFixture f(11);
  f.openFolder();
  CHECK(f.cached() == f.ids({2, 3}));

  // Request f8, then f9 before f8 is done: f8 is a neighbour of f9, so its
  // load goes on as a prefetch instead of being thrown away (SPEC 8.3).
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(8), false);
  REQUIRE(f.jobFor(f.f(8)) != nullptr);
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(9), false);
  const LoadJob* eight = f.jobFor(f.f(8));
  REQUIRE(eight != nullptr);
  CHECK(eight->role == LoadJob::Role::Prefetch);
  REQUIRE(f.jobFor(f.f(9)) != nullptr);
  CHECK(f.jobFor(f.f(9))->role == LoadJob::Role::Request);
  CHECK(f.decode.pending() == 2);

  // Back to f8 at once (within the debounce): its prefetch becomes the
  // request; f9 goes on as a prefetch.
  REQUIRE(f.key(Key::Up, true, 0, Focus::List));
  CHECK(f.jobFor(f.f(8))->role == LoadJob::Role::Request);
  CHECK(f.jobFor(f.f(9))->role == LoadJob::Role::Prefetch);
  CHECK(f.decode.pending() == 2);  // nothing new started
  f.pump();
  CHECK(f.snap().hud.displayed == f.f(8));
  CHECK(f.cached().count(f.f(9)) == 1);
}

TEST_CASE("a prefetch never pushes out a cloud more likely to be needed; it is skipped when it does not fit",
          "[loading][prefetch][memory]") {
  LoadFixture f(6);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  const uint64_t cloud = f.impl().ledger().usedBytes();  // f1 on screen, nothing else
  const uint64_t peak = f.peakOf("f2.pcd");
  // Room for f1 on screen and one decode: f2 (+1) fits, then f3 (+2) would
  // have to push out f2, which is more likely to be needed. Skipped.
  f.impl().setMemoryBudget(cloud + peak);
  f.engine->debugSetCacheEnabled(true);
  f.pump();
  CHECK(f.cached() == f.ids({2}));
  CHECK(f.impl().loadStateOf(f.f(3)) == LoadState::MetadataReady);
  CHECK_FALSE(f.impl().loadInFlight());
  f.requireWithinBudget();
}

TEST_CASE("memory samples distinguish an empty cache from completed GPU releases", "[loading][memory][cache]") {
  LoadFixture f(2);
  f.openFolder();
  REQUIRE(f.cached() == f.ids({2}));
  f.engine->debugSetCacheEnabled(false);
  const auto draining = f.snap().perf;
  CHECK(draining.cachedClouds == 0);
  CHECK(draining.memoryReservedBytes == 0);
  CHECK(draining.memoryTransientBytes > 0);
  f.pump();
  CHECK(f.snap().perf.memoryTransientBytes == 0);
  CHECK(f.snap().perf.memoryInUseBytes == draining.memoryInUseBytes - draining.memoryTransientBytes);
}

TEST_CASE("a request evicts outside the prefetch window first, then the window from its lowest priority",
          "[loading][cache][memory]") {
  LoadFixture f(9);
  f.openFolder();  // f1 shown; f2, f3 prefetched
  f.select("f6.pcd");  // f1 goes to the cache; f7, f5, f8, f4 are prefetched
  REQUIRE(f.cached() == f.ids({1, 2, 3, 4, 5, 7, 8}));
  const uint64_t cloud = f.impl().cache().find(f.f(2))->bytes;
  const uint64_t peak = f.peakOf("f9.pcd");
  // Requesting f9 must free 5.5 clouds: all five outside its window (f1-f5),
  // then -2 (f7) before -1 (f8).
  const uint64_t committed = f.impl().ledger().committedBytes();
  f.impl().setMemoryBudget(committed + peak - cloud * 11 / 2);
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(9), false);
  CHECK(f.cached() == f.ids({8}));
  // The evicted memory is on its way out: the decode waits for it (SPEC 8.4).
  CHECK(f.impl().loadStateOf(f.f(9)) == LoadState::MetadataReady);
  f.requireWithinBudget();
  f.process();  // the allocator reports the memory freed
  CHECK(f.impl().loadStateOf(f.f(9)) == LoadState::Decoding);
  f.requireWithinBudget();
  f.pump();
  CHECK(f.snap().hud.displayed == f.f(9));
  f.requireWithinBudget();
}

TEST_CASE("a file over the budget loads as a subset, is not cached, and is not prefetched",
          "[loading][subset][memory]") {
  LoadFixture f(0);
  f.write(1, 1000);
  f.write(2, 64000);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  const uint64_t cloud = f.impl().ledger().usedBytes();
  const uint64_t half = f.peakOf("f2.pcd", 32000);
  f.impl().setMemoryBudget(cloud + half);
  f.engine->debugSetCacheEnabled(true);
  f.pump();
  // The prefetch of f2 would need a subset: skipped.
  CHECK(f.cached().empty());
  CHECK(f.impl().loadStateOf(f.f(2)) == LoadState::MetadataReady);

  f.select("f2.pcd");
  UiSnapshot s = f.snap();
  REQUIRE(s.hud.displayed == f.f(2));
  CHECK(s.hud.status == LoadStatus::Subset);
  CHECK(s.hud.sourcePointCount == 64000);
  CHECK(s.hud.loadedPointCount == 32000);  // the largest whole-block subset that fits
  CHECK(s.inspector.subset);
  f.requireWithinBudget();

  f.select("f1.pcd");
  CHECK(f.snap().hud.displayed == f.f(1));
  CHECK(f.cached().count(f.f(2)) == 0);  // subsets are not kept
}

TEST_CASE("binary_compressed data that cannot be decompressed within the budget fails with the size it needs",
          "[loading][subset][memory]") {
  LoadFixture f(1);
  PcdSpec spec;
  spec.format = io::PcdDataFormat::BinaryCompressed;
  spec.width = 20000;
  spec.fields = {{"x", 'F', 4, 1}, {"y", 'F', 4, 1}, {"z", 'F', 4, 1}};
  writePcd(f.file("f2.pcd"), spec, [](uint64_t i, size_t field, uint32_t) {
    return field == 0 ? static_cast<double>(i % 100) : static_cast<double>(i / 100);
  });
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  const uint64_t cloud = f.impl().ledger().usedBytes();
  const uint64_t fixed = f.peakOf("f2.pcd", 0);
  f.impl().setMemoryBudget(cloud + fixed - 1);
  f.select("f2.pcd");
  const UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.hud.failure == FileError::ExceedsMemoryBudget);
  CHECK(s.hud.requiredBytes == fixed);
  CHECK(s.hud.displayed == f.f(1));
  CHECK(f.frame().clouds.at(0).dimmed);  // "Failed to load f2 · showing f1"
}

TEST_CASE("memory pressure: warning drops prefetched clouds, critical keeps only the screen; prefetch resumes",
          "[loading][memory][pressure]") {
  LoadFixture f(6);
  f.openFolder();
  f.clock.advance(1.0);
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // f2 from the cache; f1 is cached as shown
  f.pump();
  REQUIRE(f.cached() == f.ids({1, 3, 4}));

  f.engine->onMemoryPressure(1);
  CHECK(f.cached() == f.ids({1}));  // f3 and f4 were prefetched, never shown
  f.engine->onMemoryPressure(2);
  CHECK(f.cached().empty());
  CHECK(f.snap().hud.displayed == f.f(2));
  CHECK_FALSE(f.impl().loadInFlight());  // no prefetch under pressure

  f.engine->onMemoryPressure(0);
  REQUIRE(f.impl().loadInFlight());
  f.engine->onMemoryPressure(1);  // a running prefetch stops
  CHECK_FALSE(f.impl().loadInFlight());
  f.engine->onMemoryPressure(0);
  f.pump();
  CHECK(f.cached() == f.ids({1, 3, 4}));
}

TEST_CASE("many invalid points: the cloud moves into right-sized buffers before publishing, budget permitting",
          "[loading][memory][shrink]") {
  // An organized cloud: 1000 slots, 600 of them invalid.
  std::vector<TestPoint> points = gridCloud(kHere, 40, 25, 0.5);
  for (size_t i = 0; i < points.size(); ++i) {
    if (i % 5 != 0 && i % 5 != 1) points[i].xyz.x = std::numeric_limits<double>::quiet_NaN();
  }
  ViewFixture f;
  writeTestCloud(f.file("organized.pcd"), points);

  SECTION("shrunk") {
    f.openFolder();
    const DisplayCloud* c = f.impl().displayedCloud();
    REQUIRE(c != nullptr);
    CHECK(c->pointCount == 400);
    CHECK(f.impl().ledger().bytesOf(c->positions) == 400 * sizeof(PackedPosition));
    CHECK(f.heap.liveBytes() == 400 * sizeof(PackedPosition));  // the old buffer is gone
    CHECK(f.snap().hud.loadedPointCount == 400);
  }
  SECTION("not shrunk when the old and the new buffers would not fit together") {
    REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
    f.io.runAll();
    f.engine->processPendingEvents();  // listing, header, decode submitted
    f.io.runAll();
    f.engine->processPendingEvents();
    REQUIRE(f.decode.runNext());  // decoded, not yet processed
    f.impl().setMemoryBudget(f.impl().ledger().liveBytes() + 400 * sizeof(PackedPosition) - 1);
    f.pump();
    const DisplayCloud* c = f.impl().displayedCloud();
    REQUIRE(c != nullptr);
    CHECK(c->pointCount == 400);
    CHECK(f.impl().ledger().bytesOf(c->positions) == 1000 * sizeof(PackedPosition));
  }
}

TEST_CASE("a load passes through publishing; cancelled there it returns its memory at once",
          "[loading][state]") {
  ManualClock clock{1000.0};
  DeferredPublishAllocator gpu;
  ManualExecutor io;
  ManualExecutor decode;
  TempDir dir;
  writeTestCloud(dir.file("a.pcd"), gridCloud(kHere, 10, 10, 1.0));
  writeTestCloud(dir.file("b.pcd"), gridCloud(kHere, 12, 10, 1.0));
  EngineConfig config;
  config.physicalMemoryBytes = 16ull << 30;
  config.allocator = &gpu;
  config.clock = &clock;
  config.ioExecutor = &io;
  config.decodeExecutor = &decode;
  std::unique_ptr<Engine> engine = makeEngine(config);
  Engine::Impl& impl = engineImpl(*engine);
  engine->setViewport(1600, 1000, 2.0f);
  engine->debugSetCacheEnabled(false);
  auto run = [&] {
    for (int i = 0; i < 20; ++i) {
      io.runAll();
      decode.runAll();
      engine->processPendingEvents();
    }
  };
  REQUIRE(engine->openFolder(dir.path().c_str()) == OpenResult::Opened);
  run();
  const FileId a = impl.workspace().idForRelativePath("a.pcd");
  const FileId b = impl.workspace().idForRelativePath("b.pcd");
  CHECK(impl.loadStateOf(a) == LoadState::Publishing);
  CHECK(engine->snapshot().hud.status == LoadStatus::Loading);
  gpu.completePublishes();
  run();
  CHECK(impl.loadStateOf(a) == LoadState::Ready);
  CHECK(engine->snapshot().hud.displayed == a);
  const size_t shown = gpu.heap.liveCount();

  clock.advance(1.0);
  engine->selectFile(b, false);
  run();
  REQUIRE(impl.loadStateOf(b) == LoadState::Publishing);
  CHECK(gpu.heap.liveCount() == 2 * shown);
  KeyEvent esc;
  esc.key = Key::Escape;
  REQUIRE(engine->handleKey(esc, Focus::List));
  CHECK(gpu.heap.liveCount() == shown);  // released without waiting for the upload
  CHECK(impl.loadStateOf(b) == LoadState::Cancelled);
  gpu.completePublishes();  // late completions are ignored
  run();
  CHECK(engine->snapshot().hud.displayed == a);
  CHECK(engine->snapshot().hud.status == LoadStatus::Cancelled);
  engine->shutdown();
}

TEST_CASE("a load longer than 300 ms shows its progress", "[loading][progress]") {
  LoadFixture f(2, 2000);
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  f.settleTimers();
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(2), false);
  UiSnapshot s = f.snap();
  CHECK_FALSE(s.hud.showProgress);
  CHECK(s.hud.loadProgress == Approx(0.0));  // decoding, nothing done yet
  f.clock.advance(0.299);
  f.engine->processPendingEvents();
  CHECK_FALSE(f.snap().hud.showProgress);
  f.clock.advance(0.002);
  f.engine->processPendingEvents();
  CHECK(f.snap().hud.showProgress);
  REQUIRE(f.decode.runNext());  // every record decoded; the result not processed yet
  CHECK(f.snap().hud.loadProgress == Approx(1.0));
  f.pump();
  s = f.snap();
  CHECK(s.hud.displayed == f.f(2));
  CHECK_FALSE(s.hud.showProgress);
}

TEST_CASE("Reload Folder drops the cached clouds of removed and changed files", "[loading][cache][refresh]") {
  LoadFixture f(4);
  f.openFolder();
  REQUIRE(f.cached() == f.ids({2, 3}));
  const FileId three = f.f(3);
  std::filesystem::remove(f.file("f3.pcd"));
  f.write(2, 1200);
  bumpModificationTime(f.file("f2.pcd"));
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  CHECK(f.cached().count(three) == 0);
  // f2 changed: its old cloud went, the new one was prefetched again.
  const loading::CloudCache::Entry* two = f.impl().cache().find(f.f(2));
  REQUIRE(two != nullptr);
  CHECK(two->cloud.pointCount == 1200);
  f.requireWithinBudget();
}

TEST_CASE("the Inspector shows the selected file; what only a load tells waits for that file",
          "[loading][inspector]") {
  LoadFixture f(2, 1000);
  f.write(2, 2000);
  test::writeBytes(f.file("f3.pcd"), "VERSION 0.7\nFIELDS x y z\nSIZE 4 4 4\nTYPE F F F\nCOUNT 1 1 1\n"
                                     "WIDTH 100\nHEIGHT 1\nPOINTS 100\nDATA binary\n0123");
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  UiSnapshot s = f.snap();
  REQUIRE(s.inspector.loaded);
  CHECK(s.inspector.file == f.f(1));
  CHECK(s.inspector.loadedPointCount == 1000);

  f.clock.advance(1.0);
  f.engine->selectFile(f.f(2), false);  // loading f2, f1 still on screen
  s = f.snap();
  CHECK(s.inspector.file == f.f(2));
  CHECK(s.inspector.name == "f2.pcd");
  CHECK(s.inspector.hasHeader);
  CHECK(s.inspector.format == DataFormat::Binary);
  REQUIRE(s.inspector.fields.size() == 4);
  CHECK(s.inspector.fields[3].name == "intensity");
  CHECK(s.inspector.fields[0].kind == ScalarKind::Float);
  CHECK(s.inspector.fields[0].size == 8);
  CHECK(s.inspector.sourcePointCount == 2000);
  CHECK_FALSE(s.inspector.loaded);  // never f1's numbers
  CHECK(s.inspector.loadedPointCount == 0);

  f.pump();
  s = f.snap();
  REQUIRE(s.inspector.loaded);
  CHECK(s.inspector.loadedPointCount == 2000);
  CHECK(s.inspector.timings.totalMs >= 0.0);
  CHECK(std::max(s.inspector.displayQuantizationHorizontal, s.inspector.displayQuantizationVertical) > 0.0);
  CHECK(s.inspector.robustBoundsMin.x > kHere.x - 100.0);

  f.select("f3.pcd");  // truncated
  s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.inspector.file == f.f(3));
  CHECK_FALSE(s.inspector.loaded);
  CHECK(s.hud.displayed == f.f(2));
  CHECK(f.frame().clouds.at(0).dimmed);
}

TEST_CASE("every operation that keeps the camera changing draws within the point budget", "[loading][budget]") {
  LoadFixture f(1, 4000);
  f.openFolder();
  f.settleTimers();
  f.impl().setPointBudget(1000);
  RenderSceneSnapshot snap = f.frame();
  REQUIRE(snap.clouds.size() == 1);
  CHECK(snap.clouds[0].pointCount == 4000);  // still: every point

  const uint64_t revision = f.snap().revision;
  f.pointer(PointerKind::LeftDown, 800, 500);
  f.pointer(PointerKind::LeftDrag, 820, 500, 20, 0);
  snap = f.frame();
  CHECK(snap.clouds[0].pointCount == 1000);  // a prefix while rotating
  CHECK(snap.clouds[0].pickPointCount == 4000);
  // The performance panel learns it: the snapshot changed.
  CHECK(f.snap().revision != revision);
  CHECK(f.snap().perf.lastFramePoints == 1000);
  f.pointer(PointerKind::LeftUp, 820, 500);
  f.clock.advance(0.151);
  f.engine->processPendingEvents();
  CHECK(f.frame().clouds[0].pointCount == 4000);

  f.scroll(-3.0f);  // zoom
  CHECK(f.frame().clouds[0].pointCount == 1000);
  f.settleTimers();
  CHECK(f.frame().clouds[0].pointCount == 4000);

  // The ⌥ pick's 200 ms centring animation moves the camera too.
  f.key(Key::P);
  f.click(820, 520, static_cast<uint32_t>(Modifier::Alt));
  f.frame();  // the pick is answered; the animation starts
  f.clock.advance(0.05);
  CHECK(f.frame().clouds[0].pointCount == 1000);
  f.settleTimers();
  CHECK(f.frame().clouds[0].pointCount == 4000);
}

TEST_CASE("the first frame after a file switch is drawn within the point budget, every point 150 ms later",
          "[loading][budget]") {
  LoadFixture f(3, 4000);
  f.openFolder();
  f.settleTimers();
  f.impl().setPointBudget(1000);
  REQUIRE(f.frame().clouds[0].pointCount == 4000);
  f.clock.advance(1.0);
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // f2, from the cache: shown at once
  REQUIRE(f.snap().hud.displayed == f.f(2));
  CHECK(f.frame().clouds[0].pointCount == 1000);
  f.clock.advance(0.149);
  f.engine->processPendingEvents();
  CHECK(f.frame().clouds[0].pointCount == 1000);
  f.clock.advance(0.002);
  f.engine->processPendingEvents();
  CHECK(f.frame().clouds[0].pointCount == 4000);
  // A cloud that arrives by loading is treated the same way.
  f.engine->debugSetCacheEnabled(false);
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(1), false);
  f.pump();
  REQUIRE(f.snap().hud.displayed == f.f(1));
  CHECK(f.frame().clouds[0].pointCount == 1000);
  f.settleTimers();
  CHECK(f.frame().clouds[0].pointCount == 4000);
}

TEST_CASE("the rows' revision follows the list's content, not the selection", "[loading][rows]") {
  LoadFixture f(4, 1000);
  f.openFolder();  // f1 on screen, f2 and f3 prefetched
  const uint64_t settled = f.snap().rowsRevision;
  CHECK(f.snap().rowsRevision == settled);  // reading again changes nothing
  f.clock.advance(1.0);
  REQUIRE(f.key(Key::Down, true, 0, Focus::List));  // f2 from the cache: every row looks the same
  CHECK(f.snap().hud.selected == f.f(2));
  CHECK(f.snap().rowsRevision == settled);
  f.engine->selectFile(f.f(2), false);  // selected again: the file is checked on disk, rows stay
  CHECK(f.snap().rowsRevision == settled);
  // A prefetch that completes makes a row ready: the rows change.
  f.pump();
  CHECK(f.snap().rowsRevision != settled);
  // A load the user waits for shows its spinner: the rows change.
  f.engine->debugSetCacheEnabled(false);
  f.pump();
  const uint64_t beforeLoad = f.snap().rowsRevision;
  f.clock.advance(1.0);
  f.engine->selectFile(f.f(4), false);
  CHECK(f.engine->fileRows()[3].state == RowState::Loading);
  CHECK(f.snap().rowsRevision != beforeLoad);
}

TEST_CASE("an automatic pick renders the 61 x 61 window, a user pick 15 x 15", "[loading][pick]") {
  LoadFixture f(1, 4000);
  f.openFolder();
  f.settleTimers();
  f.key(Key::P, true, static_cast<uint32_t>(Modifier::Shift));
  RenderSceneSnapshot snap = f.frame(false);
  REQUIRE(snap.picks.size() == 1);
  CHECK(snap.picks[0].windowPx == 15);
  f.clock.advance(2.0);
  f.engine->processPendingEvents();  // the unanswered pick times out
  // Turn the pivot off screen, then start a rotation.
  CameraState& cam = f.impl().mutableCamera();
  cam.pivotWorld = cam.eyeWorld - camera::forward(cam) * 50.0;
  f.pointer(PointerKind::LeftDown, 800, 500);
  snap = f.frame(false);
  REQUIRE(snap.picks.size() == 1);
  CHECK(snap.picks[0].windowPx == 61);
}

// ---- Stress (SPEC 10) ---------------------------------------------------------------------------

TEST_CASE("300 switches and 100 cancels with picks, in random completion order: the screen ends on the "
          "selection and memory stays within the budget and returns",
          "[loading][stress][race]") {
  LoadFixture f(0);
  for (int i = 1; i <= 12; ++i) f.write(i, 400 + 300 * i, Vec3d{i % 3 == 0 ? 5000.0 * i : 0.0, 0.0, 0.0});
  f.engine->debugSetCacheEnabled(false);
  f.openFolder();
  f.settleTimers();
  const uint64_t baseline = f.impl().ledger().usedBytes();  // f1 on screen
  // A budget that holds the screen, a few cached clouds and one decode at a
  // time, so the cache evicts, decodes wait and requests become subsets.
  const uint64_t peak = f.peakOf("f12.pcd");
  f.impl().setMemoryBudget(peak + 6 * baseline);
  f.engine->debugSetCacheEnabled(true);

  std::mt19937 rng(20261129);
  auto chance = [&](int percent) { return static_cast<int>(rng() % 100) < percent; };
  std::vector<PickReadback> late;  // pick answers delivered out of order
  int cancels = 0;
  for (int step = 0; step < 300; ++step) {
    f.clock.advance(static_cast<double>(rng() % 120) / 1000.0);
    if (chance(70)) {
      f.key(chance(55) ? Key::Down : Key::Up, true, 0, Focus::List);
    } else {
      const int row = 1 + static_cast<int>(rng() % 12);
      f.engine->selectFile(f.f(row), chance(10));
    }
    if (step % 3 == 2) {
      f.key(Key::Escape, true, 0, Focus::List);
      ++cancels;
    }
    if (chance(15)) f.key(Key::P, true, static_cast<uint32_t>(Modifier::Shift));  // ⇧P
    // A frame now and then; its pick is answered now or later.
    if (chance(30)) {
      const RenderSceneSnapshot snap = buildRenderSnapshot(*f.engine);
      for (const PickRequest& request : snap.picks) {
        late.push_back(renderPickWindow(snap, request, [&](AllocationId id) {
          return static_cast<const PackedPosition*>(f.heap.data(id));
        }));
      }
    }
    if (!late.empty() && chance(40)) {
      f.engine->processPendingEvents();  // nothing else may move the pivot meanwhile
      const size_t k = rng() % late.size();
      const bool stale = late[k].viewRequestId != f.impl().viewRequestId();
      const Vec3d pivot = f.cam().pivotWorld;
      deliverPickReadback(*f.engine, late[k]);
      late.erase(late.begin() + static_cast<std::ptrdiff_t>(k));
      f.engine->processPendingEvents();
      if (stale) {  // an old pick never moves the pivot
        REQUIRE(f.cam().pivotWorld.x == pivot.x);
        REQUIRE(f.cam().pivotWorld.y == pivot.y);
        REQUIRE(f.cam().pivotWorld.z == pivot.z);
      }
    }
    // Background work finishes in any order.
    for (int k = static_cast<int>(rng() % 3); k > 0; --k) {
      if (chance(50)) {
        if (chance(50)) f.decode.runNext(); else f.decode.runLast();
      } else {
        if (chance(50)) f.io.runNext(); else f.io.runLast();
      }
      f.process();
    }
    f.engine->processPendingEvents();  // due timers
    f.requireWithinBudget();
  }
  CHECK(cancels == 100);

  // Settle on one file: the screen shows exactly the selection.
  f.pump();
  f.select("f5.pcd");
  f.settleTimers();
  f.pump();
  UiSnapshot s = f.snap();
  CHECK(s.hud.selected == f.f(5));
  CHECK(s.hud.displayed == f.f(5));
  CHECK(s.hud.status == LoadStatus::Idle);
  f.requireWithinBudget();

  // Memory returns: without the cache only the screen is left.
  f.engine->debugSetCacheEnabled(false);
  f.pump();
  f.select("f1.pcd");
  f.pump();
  CHECK(f.impl().jobs().empty());
  CHECK(f.impl().ledger().reservedBytes() == 0);
  CHECK(f.impl().ledger().releasingBytes() == 0);
  CHECK(f.impl().ledger().usedBytes() == baseline);
  CHECK(f.heap.liveBytes() == f.impl().ledger().liveBytes());
}
