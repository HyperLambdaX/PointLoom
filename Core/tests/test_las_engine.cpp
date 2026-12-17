// LAS through the Engine (SPEC 8.1, 8.3, 9.4): scanning lists .pcd, .las and
// .laz; rows carry the format and version; LAZ fails at once without a decode;
// HUD, legend and Inspector carry units, coordinate system, LAS header and
// warnings; unsupported versions name the version.

#include <catch_amalgamated.hpp>

#include <filesystem>
#include <string>

#include "facade/EngineImpl.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "pointloom/data/Stats.hpp"
#include "pointloom/render/ColorTables.hpp"
#include "support/LasTestWriter.hpp"
#include "support/ManualExecutor.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::test;

namespace fs = std::filesystem;

namespace {

struct Fixture {
  ManualClock clock{1000.0};
  HeapAllocator heap;
  ManualExecutor io;
  ManualExecutor decode;
  TempDir dir;
  std::unique_ptr<Engine> engine;

  Fixture() {
    EngineConfig config;
    config.physicalMemoryBytes = 16ull << 30;
    config.allocator = &heap;
    config.clock = &clock;
    config.ioExecutor = &io;
    config.decodeExecutor = &decode;
    engine = makeEngine(config);
    engine->setViewport(1600, 1000, 2.0f);
    engine->debugSetCacheEnabled(false);
  }
  ~Fixture() {
    if (engine) engine->shutdown();
  }

  Engine::Impl& impl() { return engineImpl(*engine); }
  fs::path file(const std::string& name) const { return dir.path() / name; }

  void pump() {
    for (int i = 0; i < 200; ++i) {
      const size_t ran = io.runAll() + decode.runAll();
      engine->processPendingEvents();
      if (ran == 0 && impl().queuedEventCount() == 0 && io.pending() == 0 && decode.pending() == 0) return;
    }
    FAIL("pump did not settle");
  }

  FileId idOf(const std::string& name) { return engineImpl(*engine).workspace().idForRelativePath(name); }

  /// Selects a file and lets the switch debounce (SPEC 8.4) run out.
  void select(const std::string& name) {
    engine->selectFile(idOf(name), false);
    clock.advance(1.0);
    engine->processPendingEvents();
    pump();
  }
  const FileRow* row(const std::string& name) {
    rows = engine->fileRows();
    for (const FileRow& r : rows) {
      if (r.name == name) return &r;
    }
    return nullptr;
  }
  UiSnapshot snap() { return engine->snapshot(); }

  std::vector<FileRow> rows;
};

LasPoint point(uint64_t i) {
  LasPoint p;
  p.x = static_cast<int32_t>(i % 40) * 100;
  p.y = static_cast<int32_t>(i / 40) * 100;
  p.z = static_cast<int32_t>(i % 7) * 10;
  p.intensity = static_cast<uint16_t>(i * 13);
  p.classification = static_cast<uint8_t>(2 + i % 3);
  p.withheld = i % 10 == 0;
  p.red = static_cast<uint16_t>(i * 300);
  return p;
}

const char* kFeetWkt =
    R"wkt(COMPOUNDCRS["NAD83 / California zone 3 (ftUS) + NAVD88 height (ftUS)",PROJCRS["NAD83 / California zone 3 (ftUS)",BASEGEOGCRS["NAD83",ANGLEUNIT["degree",0.0174532925199433]],CONVERSION["SPCS83 California zone 3 (US Survey feet)",METHOD["Lambert Conic Conformal (2SP)"]],CS[Cartesian,2],AXIS["easting (X)",east,LENGTHUNIT["US survey foot",0.304800609601219]],AXIS["northing (Y)",north,LENGTHUNIT["US survey foot",0.304800609601219]],ID["EPSG",2227]],VERTCRS["NAVD88 height (ftUS)",VDATUM["North American Vertical Datum 1988"],CS[vertical,1],AXIS["gravity-related height (H)",up,LENGTHUNIT["US survey foot",0.304800609601219]],ID["EPSG",6360]]])wkt";

void writeFolder(Fixture& f) {
  PcdSpec pcd;
  pcd.width = 64;
  pcd.fields = {{"x", 'F', 8, 1}, {"y", 'F', 8, 1}, {"z", 'F', 8, 1}};
  ReferenceCloud ref;
  writePcd(f.file("a_scan.pcd"), pcd, ref.valueFn(pcd));

  LasSpec feet;
  feet.versionMinor = 4;
  feet.pointFormat = 7;
  feet.pointCount = 400;
  feet.scale = {0.01, 0.01, 0.01};
  feet.offset = {6000000.0, 2000000.0, 0.0};
  feet.globalEncoding = 0x10;
  feet.vlrs.push_back(wktRecord(kFeetWkt));
  writeLas(f.file("b_feet.las"), feet, point);

  LasSpec laz = feet;
  laz.formatFlags = 0x80;
  laz.vlrs = geoTiffRecords({{1024, 1}, {3072, 32650}, {3076, 9001}}, {{3073, "WGS 84 / UTM zone 50N"}});
  laz.globalEncoding = 0;
  writeLas(f.file("c_tile.laz"), laz, point);

  LasSpec old;
  old.versionMinor = 1;
  old.pointCount = 10;
  writeLas(f.file("d_old.las"), old, point);

  LasSpec geo;
  geo.versionMinor = 2;
  geo.pointFormat = 3;
  geo.pointCount = 100;
  geo.scale = {1e-7, 1e-7, 0.001};
  geo.offset = {117.0, 31.0, 0.0};
  geo.vlrs = geoTiffRecords({{1024, 2}, {2048, 4326}}, {{2049, "WGS 84"}});
  writeLas(f.file("e_geo.las"), geo, point);
}

}  // namespace

TEST_CASE("An unsupported LAZ layer leaves the overlay budget available", "[las][engine][overlay]") {
  Fixture f;
  writeFolder(f);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.engine->perform(Action::ToggleOverlayMode);
  f.engine->setVisible(f.idOf("c_tile.laz"), true);
  f.pump();
  REQUIRE(f.row("c_tile.laz")->error == FileError::LazUnsupported);

  const FileId las = f.idOf("b_feet.las");
  const auto& header = *f.impl().workspace().find(las)->header;
  const auto peak = io::estimateDecodePeakBytes(header, io::planDecode(header));
  f.impl().setMemoryBudget(f.impl().ledger().committedBytes() + peak);
  f.engine->setVisible(las, true);
  f.pump();
  CHECK(f.snap().perf.visibleLoadedPoints == 464);
}

TEST_CASE("Replacing an active LAS with LAZ drops stale points and recovers on refresh", "[las][engine]") {
  Fixture f;
  writeFolder(f);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.select("b_feet.las");
  REQUIRE(f.snap().hud.loadedPointCount == 400);

  const bool overlay = GENERATE(false, true);
  const uint64_t otherPoints = overlay ? 64 : 0;
  if (overlay) {
    f.engine->perform(Action::ToggleOverlayMode);
    f.engine->setVisible(f.idOf("a_scan.pcd"), true);
    f.pump();
  }
  REQUIRE(f.snap().perf.visibleLoadedPoints == 400 + otherPoints);
  CameraState& camera = f.impl().mutableCamera();
  camera.eyeWorld.x += 1.0;
  camera.pivotSource = PivotSource::Picked;
  camera.pivotWorld.x += 3.0;
  const CameraState before = camera;
  fs::copy_file(f.file("c_tile.laz"), f.file("b_feet.las"), fs::copy_options::overwrite_existing);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  const auto failed = f.snap();
  CHECK(failed.hud.failure == FileError::LazUnsupported);
  CHECK(failed.hud.displayed == 0);
  CHECK_FALSE(failed.inspector.loaded);
  CHECK(failed.perf.visibleLoadedPoints == otherPoints);
  CHECK(buildRenderSnapshot(*f.engine).clouds.size() == (otherPoints ? 1 : 0));

  LasSpec replacement;
  replacement.pointCount = 333;
  replacement.offset = {6000000.0, 2000000.0, 0.0};
  writeLas(f.file("b_feet.las"), replacement, point);
  f.engine->perform(Action::ReloadFolder);
  f.pump();
  const auto recovered = f.snap();
  CHECK(recovered.hud.status == LoadStatus::Idle);
  CHECK(recovered.hud.loadedPointCount == 333);
  CHECK(recovered.perf.visibleLoadedPoints == otherPoints + 333);
  CHECK(camera.eyeWorld.x == before.eyeWorld.x);
  CHECK(camera.pivotSource == PivotSource::Picked);
  CHECK(camera.pivotWorld.x == before.pivotWorld.x);
}

TEST_CASE("Overlay shares physical height colors across metres and feet", "[las][engine][overlay]") {
  Fixture f;
  LasSpec layer;
  layer.pointCount = 400;
  layer.scale.z = 0.3048;
  writeLas(f.file("a.las"), layer, point);
  layer.scale.z = 1;
  layer.vlrs = geoTiffRecords({{4099, 9002}}, {});
  writeLas(f.file("b.las"), layer, point);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.engine->perform(Action::ToggleOverlayMode);
  f.engine->perform(Action::ColorHeight);
  f.engine->setVisible(f.idOf("b.las"), true);
  f.pump();
  const auto frame = buildRenderSnapshot(*f.engine);
  REQUIRE(frame.clouds.size() == 2);
  const auto& metres = frame.clouds[0];
  const auto& feet = frame.clouds[1];
  CHECK(metres.heightLowLocal == Catch::Approx(feet.heightLowLocal * 0.3048));
  CHECK(metres.heightHighLocal == Catch::Approx(feet.heightHighLocal * 0.3048));
  CHECK(f.snap().legend.high == Catch::Approx(60 * 0.3048));
  f.select("b.las");
  CHECK(f.snap().legend.heightUnit.kind == LengthUnit::Foot);
  CHECK(f.snap().legend.high == Catch::Approx(60));
}

TEST_CASE("LAS in the workspace: rows, LAZ and unsupported versions", "[las][engine]") {
  Fixture f;
  writeFolder(f);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();

  REQUIRE(f.engine->fileRows().size() == 5);
  const FileRow* a = f.row("a_scan.pcd");
  REQUIRE(a != nullptr);
  CHECK(a->format == FileFormat::Pcd);
  CHECK(a->versionMajor == 0);

  const FileRow* b = f.row("b_feet.las");
  REQUIRE(b != nullptr);
  CHECK(b->format == FileFormat::Las);
  CHECK(b->versionMajor == 1);
  CHECK(b->versionMinor == 4);
  CHECK(b->pointCount == 400);
  CHECK(b->state != RowState::Failed);

  // LAZ: the header is read (points, version), the row fails right after the scan.
  const FileRow* c = f.row("c_tile.laz");
  REQUIRE(c != nullptr);
  CHECK(c->format == FileFormat::Laz);
  CHECK(c->versionMinor == 4);
  CHECK(c->pointCount == 400);
  CHECK(c->state == RowState::Failed);
  CHECK(c->error == FileError::LazUnsupported);

  const FileRow* d = f.row("d_old.las");
  REQUIRE(d != nullptr);
  CHECK(d->format == FileFormat::Las);
  CHECK(d->state == RowState::Failed);
  CHECK(d->error == FileError::UnsupportedVersion);
  CHECK(d->errorDetail == "1.1");

  // Selecting the LAZ file fails at once: no decode is started.
  f.engine->selectFile(f.idOf("c_tile.laz"), false);
  f.io.runAll();
  f.engine->processPendingEvents();
  CHECK(f.decode.pending() == 0);
  f.pump();
  UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.hud.failure == FileError::LazUnsupported);
  CHECK(s.hud.selectedFormat == FileFormat::Laz);
  CHECK(s.inspector.fileFormat == FileFormat::Laz);
  CHECK(s.inspector.hasLas);
  CHECK(s.inspector.las.compressed);
  CHECK(s.inspector.crs.source == CrsSourceKind::GeoTiff);
  CHECK(s.inspector.crs.epsg == 32650);
  CHECK(s.inspector.crs.name == "WGS 84 / UTM zone 50N");
  CHECK_FALSE(s.inspector.loaded);

  // An unsupported version names it.
  f.select("d_old.las");
  s = f.snap();
  CHECK(s.hud.status == LoadStatus::Failed);
  CHECK(s.hud.failure == FileError::UnsupportedVersion);
  CHECK(s.hud.failureDetail == "1.1");
  CHECK(s.hud.selectedFormat == FileFormat::Las);
}

TEST_CASE("LAS in the HUD, legend and Inspector: units, coordinate system, header", "[las][engine]") {
  Fixture f;
  writeFolder(f);
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();

  f.select("b_feet.las");
  UiSnapshot s = f.snap();
  REQUIRE(s.hud.displayed == f.idOf("b_feet.las"));
  CHECK(s.hud.status == LoadStatus::Idle);
  CHECK(s.hud.horizontalUnit.kind == LengthUnit::UsSurveyFoot);
  CHECK(s.hud.verticalUnit.kind == LengthUnit::UsSurveyFoot);
  CHECK_FALSE(s.hud.geographic);
  // 0.01 US ft is about 3 mm: no hint.
  CHECK(s.hud.sourceQuantization == Catch::Approx(0.01 * 1200.0 / 3937.0));
  CHECK_FALSE(s.hud.coarseQuantization);
  CHECK(s.hasColors);
  CHECK(s.hasLabels);

  f.engine->perform(Action::ColorHeight);
  s = f.snap();
  CHECK(s.legend.mode == ColorMode::Height);
  CHECK(s.legend.heightUnit.kind == LengthUnit::UsSurveyFoot);

  const InspectorInfo& in = s.inspector;
  CHECK(in.fileFormat == FileFormat::Las);
  REQUIRE(in.hasLas);
  CHECK(in.las.versionMinor == 4);
  CHECK(in.las.pointFormat == 7);
  CHECK(in.las.recordLength == 36);
  CHECK(in.las.extraBytes == 0);
  CHECK(in.las.systemIdentifier == "PointLoom tests");
  CHECK(in.las.generatingSoftware == "LasTestWriter");
  CHECK(in.las.creationYear == 2026);
  CHECK(in.las.scale.x == 0.01);
  CHECK(in.las.offset.x == 6000000.0);
  CHECK(in.crs.source == CrsSourceKind::Wkt);
  CHECK(in.crs.epsg == 2227);
  CHECK(in.crs.verticalEpsg == 6360);
  CHECK(in.crs.wkt == kFeetWkt);
  CHECK(in.horizontalUnit.kind == LengthUnit::UsSurveyFoot);
  CHECK(in.warnings.empty());
  CHECK(in.loaded);
  CHECK(in.withheldPointCount == 40);
  CHECK(in.displayQuantizationHorizontalMetres ==
        Catch::Approx(in.displayQuantizationHorizontal * 0.304800609601219).epsilon(1e-9));
  bool bitField = false;
  for (const InspectorField& field : in.fields) bitField = bitField || field.bits > 0;
  CHECK(bitField);
  CHECK(in.format == DataFormat::Unknown);  // PCD DATA only

  // Geographic coordinates: flagged, degrees; the source spacing in metres.
  f.select("e_geo.las");
  s = f.snap();
  REQUIRE(s.hud.displayed == f.idOf("e_geo.las"));
  CHECK(s.hud.geographic);
  CHECK(s.hud.horizontalUnit.kind == LengthUnit::Degree);
  CHECK(s.hud.verticalUnit.kind == LengthUnit::Metre);
  CHECK(s.hud.sourceQuantization == Catch::Approx(1e-7 * 111319.49).epsilon(1e-4));
  CHECK(s.hud.coarseQuantization);
  // Local magnitudes and display spacing in the file's units, x / y (degrees)
  // and z (metres) apart: the raw z magnitude (~0.03) is the larger number.
  const InspectorInfo& g = s.inspector;
  REQUIRE(g.loaded);
  CHECK(g.maxLocalHorizontal < 0.001);
  CHECK(g.maxLocalVertical >= 0.02);
  CHECK(g.displayQuantizationHorizontal == float32Spacing(g.maxLocalHorizontal));
  CHECK(g.displayQuantizationVertical == float32Spacing(g.maxLocalVertical));
  // The x / y spacing in metres on the equatorial arc, for the Inspector's "(≈ …)".
  CHECK(g.displayQuantizationHorizontalMetres ==
        Catch::Approx(g.displayQuantizationHorizontal * 111319.49).epsilon(1e-6));
  CHECK_FALSE(g.largeLocalMagnitude);

  // PCD: no units, no coordinate system, PCD header facts.
  f.select("a_scan.pcd");
  s = f.snap();
  CHECK(s.hud.horizontalUnit.kind == LengthUnit::Unspecified);
  CHECK_FALSE(s.hud.geographic);
  CHECK(s.inspector.fileFormat == FileFormat::Pcd);
  CHECK_FALSE(s.inspector.hasLas);
  CHECK(s.inspector.crs.source == CrsSourceKind::None);
  CHECK(s.inspector.format == DataFormat::Binary);
}

TEST_CASE("LAS header warnings reach the Inspector", "[las][engine]") {
  Fixture f;
  LasSpec spec;
  spec.versionMinor = 2;
  spec.pointFormat = 6;  // not defined for 1.2: warning, read anyway
  spec.pointCount = 50;
  writeLas(f.file("mismatch.las"), spec, point);
  REQUIRE(f.engine->openFile(f.file("mismatch.las").c_str()) == OpenResult::Opened);
  f.pump();
  const UiSnapshot s = f.snap();
  CHECK(s.hud.status == LoadStatus::Idle);
  CHECK(s.hud.loadedPointCount == 50);
  REQUIRE(s.inspector.warnings.size() == 1);
  CHECK(s.inspector.warnings[0].kind == HeaderWarningKind::PointFormatVersion);
  CHECK(s.inspector.warnings[0].token == "1.2/6");
}

TEST_CASE("Label colours: LAS uses the ASPRS classes, PCD the categorical palette, per cloud",
          "[las][engine][color]") {
  // SPEC 8.6: LAS classification is defined as ASPRS classes. Automatic (the
  // default) picks per cloud, so an overlay of LAS and PCD keeps both right.
  Fixture f;
  LasSpec las;
  las.pointCount = 400;  // classifications 2-4
  writeLas(f.file("a.las"), las, point);
  PcdSpec pcd;
  pcd.width = 100;
  pcd.fields = {{"x", 'F', 4, 1}, {"y", 'F', 4, 1}, {"z", 'F', 4, 1}, {"label", 'U', 4, 1}};
  writePcd(f.file("b.pcd"), pcd, [](uint64_t i, size_t field, uint32_t) {
    return field == 3 ? static_cast<double>(2 + i % 3) : static_cast<double>(i % 10) * (field + 1);
  });
  REQUIRE(f.engine->openFolder(f.dir.path().c_str()) == OpenResult::Opened);
  f.pump();
  f.select("a.las");
  f.engine->perform(Action::ColorLabel);
  UiSnapshot s = f.snap();
  REQUIRE(s.legend.mode == ColorMode::Label);
  CHECK(s.labelPalette == LabelPalette::Automatic);
  CHECK(s.legend.labelPalette == LabelPalette::Asprs);
  REQUIRE_FALSE(s.legend.classes.empty());
  const Color8 asprs2 = color::labelColor(LabelPalette::Asprs, 2);
  CHECK(s.legend.classes[0].color.r == asprs2.r);
  CHECK(s.legend.classes[0].color.g == asprs2.g);
  CHECK(s.legend.classes[0].color.b == asprs2.b);

  f.engine->perform(Action::ToggleOverlayMode);
  f.engine->setVisible(f.idOf("b.pcd"), true);
  f.pump();
  auto palettes = [&] {
    const RenderSceneSnapshot frame = buildRenderSnapshot(*f.engine);
    REQUIRE(frame.clouds.size() == 2);
    // The LAS cloud has more points, so it is drawn first (8.8).
    REQUIRE(frame.clouds[0].pointCount == 400);
    return std::pair{frame.clouds[0].labelPalette, frame.clouds[1].labelPalette};
  };
  CHECK(palettes() == std::pair{LabelPalette::Asprs, LabelPalette::Categorical});
  f.select("b.pcd");
  CHECK(f.snap().legend.labelPalette == LabelPalette::Categorical);

  // A chosen palette applies to every cloud.
  f.engine->setLabelPalette(LabelPalette::Asprs);
  CHECK(palettes() == std::pair{LabelPalette::Asprs, LabelPalette::Asprs});
  CHECK(f.snap().legend.labelPalette == LabelPalette::Asprs);
  f.engine->setLabelPalette(LabelPalette::Categorical);
  CHECK(palettes() == std::pair{LabelPalette::Categorical, LabelPalette::Categorical});
  f.engine->setLabelPalette(LabelPalette::Automatic);
  CHECK(palettes() == std::pair{LabelPalette::Asprs, LabelPalette::Categorical});
}
