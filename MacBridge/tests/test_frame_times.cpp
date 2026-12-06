#include <catch_amalgamated.hpp>

#include "FrameTimes.hpp"

using pointloom::mac::FrameStats;
using pointloom::mac::FrameTimes;

TEST_CASE("frame rate of continuous drawing", "[bridge][frames]") {
  FrameTimes times;
  for (int i = 0; i <= 30; ++i) times.completed(5.0, 10.0 + i / 60.0);
  const FrameStats s = times.stats(10.5 + 0.01);
  CHECK(s.frames == 31);
  CHECK(s.framesPerSecond == Catch::Approx(60.0));
  CHECK(s.frameIntervalMs == Catch::Approx(1000.0 / 60.0));
  CHECK(s.gpuMs == Catch::Approx(5.0));
}

TEST_CASE("a short burst of frames has no frame rate", "[bridge][frames]") {
  // Two frames queued on the GPU (a full redraw, then a resize) complete
  // 20 µs apart: not 50,000 fps (M5 manual check).
  FrameTimes times;
  times.completed(140.0, 10.0);
  times.completed(4.0, 10.00002);
  FrameStats s = times.stats(10.1);
  CHECK(s.frames == 2);
  CHECK(s.framesPerSecond == 0.0);
  CHECK(s.frameIntervalMs == 0.0);
  CHECK(s.gpuMs == Catch::Approx(72.0));

  // Drawing on: once the run spans a quarter of a second, a rate.
  for (int i = 1; i <= 15; ++i) times.completed(4.0, 10.00002 + i / 60.0);
  s = times.stats(10.3);
  CHECK(s.frames == 17);
  CHECK(s.framesPerSecond > 0.0);
  CHECK(s.framesPerSecond < 70.0);
}

TEST_CASE("idle after half a second without frames", "[bridge][frames]") {
  FrameTimes times;
  CHECK(times.stats(1.0).frames == 0);
  for (int i = 0; i <= 30; ++i) times.completed(5.0, 10.0 + i / 60.0);
  const FrameStats s = times.stats(10.5 + 0.51);
  CHECK(s.frames == 0);
  CHECK(s.framesPerSecond == 0.0);
}
