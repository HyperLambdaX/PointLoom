// Render snapshot and the camera-relative coordinate chain (SPEC 8.6, ADR-002).

#include <catch_amalgamated.hpp>
#include <cmath>

#include "EngineTestSupport.hpp"
#include "data/SyntheticCloud.hpp"

using namespace pointloom;
using namespace pointloom::test;
using Catch::Approx;

namespace {

/// Mirrors the vertex shader in float: pView = viewRotation * (local + originRel).
std::array<float, 3> shaderViewPosition(const RenderSceneSnapshot& snap, const DrawCloud& cloud,
                                        const PackedPosition& local) {
  const float rel[3] = {local.x + cloud.originRel[0], local.y + cloud.originRel[1], local.z + cloud.originRel[2]};
  std::array<float, 3> out{};
  for (int r = 0; r < 3; ++r) {
    out[static_cast<size_t>(r)] = snap.viewRotation.m[0 * 4 + r] * rel[0] + snap.viewRotation.m[1 * 4 + r] * rel[1] +
                                  snap.viewRotation.m[2 * 4 + r] * rel[2];
  }
  return out;
}

}  // namespace

TEST_CASE("no viewport or no data means nothing to draw", "[render]") {
  ManualClock clock;
  EngineConfig config;
  config.clock = &clock;
  auto engine = makeEngine(config);
  const RenderSceneSnapshot snap = buildRenderSnapshot(*engine);
  REQUIRE(snap.empty());
  REQUIRE(snap.frameId == 1);
  REQUIRE(buildRenderSnapshot(*engine).frameId == 2);
}

TEST_CASE("snapshot carries camera-relative origins computed in double", "[render]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(10000));
  const RenderSceneSnapshot snap = buildRenderSnapshot(*f.engine);
  REQUIRE(snap.clouds.size() == 1);
  const DrawCloud& cloud = snap.clouds[0];
  REQUIRE(cloud.pointCount == 10000);
  REQUIRE(cloud.positions != 0);
  REQUIRE(snap.viewportWidthPx == 1600);
  REQUIRE(snap.viewportHeightPx == 1000);
  REQUIRE(snap.pointSizePx == Approx(4.0f));  // 2 pt at 2x

  const CameraState& cam = f.impl().camera();
  const Vec3d origin = f.impl().displayedCloud()->stats.origin;
  const Vec3d offset = origin - cam.eyeWorld;
  REQUIRE(cloud.originRel[0] == static_cast<float>(offset.x));
  REQUIRE(cloud.originRel[1] == static_cast<float>(offset.y));
  REQUIRE(cloud.originRel[2] == static_cast<float>(offset.z));
  // Converting first and subtracting in float would lose precision at UTM scale.
  const float naive = static_cast<float>(origin.y) - static_cast<float>(cam.eyeWorld.y);
  REQUIRE(std::fabs(naive - cloud.originRel[1]) > 1e-4f);
}

TEST_CASE("snapshot matrices are column-major rotation and reverse-Z projection", "[render]") {
  EngineFixture f;
  REQUIRE(f.loadSynthetic(1000));
  const RenderSceneSnapshot snap = buildRenderSnapshot(*f.engine);
  const Mat3d rot = camera::viewRotation(f.impl().camera());
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) REQUIRE(snap.viewRotation.m[c * 4 + r] == static_cast<float>(rot.m[r][c]));
  }
  REQUIRE(snap.viewRotation.m[15] == 1.0f);
  REQUIRE(snap.viewRotation.m[12] == 0.0f);  // no translation
  REQUIRE(snap.projection.m[2 * 4 + 3] == -1.0f);  // row 3, column 2: w = -z
  REQUIRE(snap.projection.m[3 * 4 + 2] == static_cast<float>(camera::kNearPlane));
  REQUIRE(snap.projection.m[3 * 4 + 3] == 0.0f);
}

TEST_CASE("the coordinate chain gives the same view-space shape at 0, 1e6 and 1e7", "[render][precision]") {
  // Same synthetic shape at three offsets, camera at the same relative pose.
  // View-space positions computed like the shader must agree closely; the
  // naive float-world path must visibly fail at 1e7.
  const Vec3d centers[] = {{0.0, 0.0, 50.0}, {1e6, 1e6, 50.0}, {1e7, 1e7, 50.0}};
  std::vector<std::vector<std::array<float, 3>>> views;
  std::vector<double> naiveErrors;
  for (const Vec3d& center : centers) {
    SyntheticCloudSpec spec;
    spec.pointCount = 4000;
    spec.center = center;
    spec.length = 60.0;
    spec.width = 10.0;
    std::vector<PackedPosition> local(spec.pointCount);
    const auto stats = generateSyntheticCloud(spec, local.data(), nullptr);
    REQUIRE(stats);

    CameraState cam;
    cam.eyeWorld = center + Vec3d{-40.0, -30.0, 25.0};
    cam.yaw = degToRad(35.0);
    cam.pitch = degToRad(-25.0);
    Viewport vp;
    vp.widthPx = 1000;
    vp.heightPx = 800;
    RenderSceneSnapshot snap;
    const Mat3d rot = camera::viewRotation(cam);
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) snap.viewRotation.m[c * 4 + r] = static_cast<float>(rot.m[r][c]);
    DrawCloud cloud;
    const Vec3d offset = stats->origin - cam.eyeWorld;
    cloud.originRel[0] = static_cast<float>(offset.x);
    cloud.originRel[1] = static_cast<float>(offset.y);
    cloud.originRel[2] = static_cast<float>(offset.z);

    std::vector<std::array<float, 3>> view;
    double naiveMax = 0.0;
    for (uint64_t i = 0; i < spec.pointCount; ++i) {
      view.push_back(shaderViewPosition(snap, cloud, local[i]));
      // Control: world coordinates stored as float, camera subtracted in float.
      const Vec3d w = syntheticPoint(spec, i);
      const float rel[3] = {static_cast<float>(w.x) - static_cast<float>(cam.eyeWorld.x),
                            static_cast<float>(w.y) - static_cast<float>(cam.eyeWorld.y),
                            static_cast<float>(w.z) - static_cast<float>(cam.eyeWorld.z)};
      const Vec3d exact = w - cam.eyeWorld;
      naiveMax = std::max({naiveMax, std::fabs(rel[0] - exact.x), std::fabs(rel[1] - exact.y)});
    }
    views.push_back(std::move(view));
    naiveErrors.push_back(naiveMax);
  }

  for (size_t k = 1; k < views.size(); ++k) {
    double maxDiff = 0.0;
    for (size_t i = 0; i < views[0].size(); ++i) {
      for (size_t a = 0; a < 3; ++a) maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(views[k][i][a] - views[0][i][a])));
    }
    INFO("offset index " << k << " max view-space difference " << maxDiff << " m");
    REQUIRE(maxDiff < 1e-4);  // sub-millimetre agreement
  }
  REQUIRE(naiveErrors[0] < 1e-4);
  REQUIRE(naiveErrors[2] > 0.25);  // float world coordinates are off by decimetres at 1e7
}
