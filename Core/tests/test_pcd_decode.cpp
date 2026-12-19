// PCD decoding against generated files (SPEC 10 readers): the three DATA
// formats x F4 / F8 coordinates x field combinations x invalid points x CRLF
// x organized clouds, plus empty / single / all-invalid clouds, subsets and
// the block shuffle.

#include <catch_amalgamated.hpp>

#include <cstring>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "data/Random.hpp"
#include "data/RenderCloud.hpp"
#include "io/CloudDecoder.hpp"
#include "pointloom/backend/GpuAllocator.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

struct Combo {
  const char* name;
  std::vector<TestField> extra;  // fields after x y z
  bool writeCount = true;
};

std::vector<Combo> combos() {
  return {
      {"xyz", {}},
      {"intensity_f4", {{"intensity", 'F', 4, 1}}},
      {"intensity_u1", {{"intensity", 'U', 1, 1}}},
      {"intensity_u2", {{"intensity", 'U', 2, 1}}},
      {"rgb_f4", {{"rgb", 'F', 4, 1}}},
      {"rgb_u4", {{"rgb", 'U', 4, 1}}},
      {"rgba_label", {{"rgba", 'U', 4, 1}, {"label", 'U', 4, 1}}},
      {"padding", {{"_", 'U', 1, 4}, {"intensity", 'F', 4, 1}, {"_", 'U', 1, 12}}},
      {"count_gt_1", {{"normal", 'F', 4, 3}, {"intensity", 'F', 4, 1}}},
      {"extra_fields", {{"cluster_id", 'U', 4, 1}, {"ring", 'U', 2, 1}, {"timestamp", 'F', 8, 1}, {"label", 'U', 2, 1}}},
      {"no_count", {{"intensity", 'F', 4, 1}}, false},
      {"separate_rgb", {{"r", 'U', 1, 1}, {"g", 'U', 1, 1}, {"b", 'U', 1, 1}}},
  };
}

const char* formatName(PcdDataFormat f) {
  switch (f) {
    case PcdDataFormat::Ascii: return "ascii";
    case PcdDataFormat::Binary: return "binary";
    case PcdDataFormat::BinaryCompressed: return "binary_compressed";
  }
  return "?";
}

PcdSpec makeSpec(PcdDataFormat format, uint32_t xyzSize, const Combo& combo, uint64_t width, uint64_t height) {
  PcdSpec spec;
  spec.format = format;
  spec.width = width;
  spec.height = height;
  spec.writeCount = combo.writeCount;
  spec.fields = {{"x", 'F', xyzSize, 1}, {"y", 'F', xyzSize, 1}, {"z", 'F', xyzSize, 1}};
  spec.fields.insert(spec.fields.end(), combo.extra.begin(), combo.extra.end());
  return spec;
}

Rgba8 expectedColor(const PcdHeader& h, uint64_t i) {
  switch (h.colorSource) {
    case ColorSource::Rgba:
      return Rgba8{static_cast<uint8_t>(refRed(i)), static_cast<uint8_t>(refGreen(i)), static_cast<uint8_t>(refBlue(i)),
                   static_cast<uint8_t>(refAlpha(i))};
    case ColorSource::Rgb:
    case ColorSource::SeparateRgb:
    case ColorSource::Rgb16:
      return Rgba8{static_cast<uint8_t>(refRed(i)), static_cast<uint8_t>(refGreen(i)), static_cast<uint8_t>(refBlue(i)),
                   255};
    case ColorSource::None: break;
  }
  return Rgba8{0, 0, 0, 0};
}

/// Every display point maps to a distinct valid source record whose values
/// match the reference exactly; every valid record is displayed (full load).
void checkAgainstReference(const PcdHeader& h, const DecodeResult& r, const DisplayBuffers& b,
                           const ReferenceCloud& ref, bool fullLoad) {
  REQUIRE(r.ok());
  const uint64_t n = h.pointCount;
  uint64_t validCount = 0;
  Bounds3d expectedBounds;
  for (uint64_t i = 0; i < n; ++i) {
    if (!ref.valid(i)) continue;
    ++validCount;
    expectedBounds.extend(ref.xyz(i));
  }
  CHECK(r.stats.sourcePointCount == n);
  CHECK(r.stats.validPointCount == validCount);
  if (fullLoad) CHECK(r.stats.loadedPointCount == validCount);
  CHECK(r.indexMap.displayCount() == r.stats.loadedPointCount);
  if (validCount > 0) {
    CHECK(r.stats.sourceBounds.min.x == expectedBounds.min.x);
    CHECK(r.stats.sourceBounds.max.y == expectedBounds.max.y);
    CHECK(r.stats.sourceBounds.min.z == expectedBounds.min.z);
  } else {
    CHECK(r.stats.sourceBounds.empty());
  }

  std::vector<char> seen(static_cast<size_t>(n), 0);
  const Vec3d o = r.stats.origin;
  uint64_t mismatches = 0;
  for (uint64_t d = 0; d < r.stats.loadedPointCount; ++d) {
    const uint64_t rec = r.indexMap.sourceRecord(d);
    REQUIRE(rec < n);
    REQUIRE(ref.valid(rec));
    REQUIRE(seen[rec] == 0);
    seen[rec] = 1;
    const Vec3d e = ref.xyz(rec);
    const PackedPosition& p = b.positions[d];
    if (o.x + p.x != e.x || o.y + p.y != e.y || o.z + p.z != e.z) ++mismatches;
    if (h.hasIntensity() && b.intensity[d] != static_cast<float>(refIntensity(rec))) ++mismatches;
    if (h.hasColor()) {
      const Rgba8 c = b.rgba[d], ec = expectedColor(h, rec);
      if (c.r != ec.r || c.g != ec.g || c.b != ec.b || c.a != ec.a) ++mismatches;
    }
    if (h.hasLabel() && b.label[d] != refLabel(rec)) ++mismatches;
  }
  CHECK(mismatches == 0);
}

}  // namespace

TEST_CASE("Decoding matches the reference for every format, field combination and variant", "[pcd][decode]") {
  TempDir dir;
  const std::vector<Combo> all = combos();
  int files = 0;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    for (uint32_t xyzSize : {4u, 8u}) {
      for (const Combo& combo : all) {
        for (int variant = 0; variant < 8; ++variant) {
          const bool invalid = (variant & 1) != 0;
          const bool crlf = (variant & 2) != 0;
          const bool organized = (variant & 4) != 0;
          // 1073 records: not a multiple of 32, so the last block is partial.
          PcdSpec spec = makeSpec(format, xyzSize, combo, organized ? 37 : 1073, organized ? 29 : 1);
          spec.crlf = crlf;
          ReferenceCloud ref;
          ref.invalidPoints = invalid;
          ref.base = xyzSize == 8 ? Vec3d{1.0e6, 2.0e6, 100.0} : Vec3d{100.0, -200.0, 5.0};

          CAPTURE(formatName(format), xyzSize, combo.name, invalid, crlf, organized);
          const auto path = dir.file("m" + std::to_string(files++) + ".pcd");
          writePcd(path, spec, ref.valueFn(spec));

          PcdHeader header;
          DisplayBuffers buffers;
          const DecodeResult r = decodeFile(path, buffers, {}, &header);
          REQUIRE(r.ok());
          CHECK(header.width == spec.width);
          CHECK(header.height == spec.height);
          checkAgainstReference(header, r, buffers, ref, true);

          // Tiny chunks exercise records and lines split across reads; the
          // result must be identical byte for byte.
          DecodeOptions small;
          small.chunkBytes = 333;
          DisplayBuffers buffers2;
          const DecodeResult r2 = decodeFile(path, buffers2, small);
          REQUIRE(r2.ok());
          CHECK(r2.stats.loadedPointCount == r.stats.loadedPointCount);
          CHECK(std::memcmp(buffers2.positions.data(), buffers.positions.data(),
                            static_cast<size_t>(r.stats.loadedPointCount) * sizeof(PackedPosition)) == 0);
          CHECK(r2.stats.origin.x == r.stats.origin.x);
        }
      }
    }
  }
}

TEST_CASE("ASCII variants written by different PCL versions decode the same", "[pcd][decode][ascii]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;

  SECTION("padding fields without tokens (PCL's writer)") {
    PcdSpec spec = makeSpec(PcdDataFormat::Ascii, 4, combos()[7], 300, 1);
    spec.asciiPaddingTokens = false;
    const auto path = dir.file("pad.pcd");
    writePcd(path, spec, ref.valueFn(spec));
    PcdHeader header;
    DisplayBuffers buffers;
    const DecodeResult r = decodeFile(path, buffers, {}, &header);
    checkAgainstReference(header, r, buffers, ref, true);
  }
  SECTION("float rgb written as a float instead of the bit pattern") {
    PcdSpec spec = makeSpec(PcdDataFormat::Ascii, 4, combos()[4], 300, 1);
    spec.asciiPackedColorAsFloat = true;
    // Only colours whose bit pattern is not NaN survive printing a float; use alpha 0.
    ReferenceCloud noAlpha = ref;
    const auto value = [&](uint64_t i, size_t f, uint32_t e) {
      if (spec.fields[f].name == "rgb") return static_cast<double>(refRgbBits(i) & 0x00FFFFFFu);
      return noAlpha.value(spec.fields[f].name, i, e);
    };
    const auto path = dir.file("rgbfloat.pcd");
    writePcd(path, spec, value);
    PcdHeader header;
    DisplayBuffers buffers;
    const DecodeResult r = decodeFile(path, buffers, {}, &header);
    checkAgainstReference(header, r, buffers, ref, true);
  }
}

TEST_CASE("Empty, single-point and all-invalid clouds", "[pcd][decode]") {
  TempDir dir;
  int files = 0;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    CAPTURE(formatName(format));
    const Combo combo{"intensity", {{"intensity", 'F', 4, 1}}};
    {  // empty
      const PcdSpec spec = makeSpec(format, 4, combo, 0, 1);
      ReferenceCloud ref;
      const auto path = dir.file("e" + std::to_string(files++) + ".pcd");
      writePcd(path, spec, ref.valueFn(spec));
      DisplayBuffers buffers;
      const DecodeResult r = decodeFile(path, buffers);
      REQUIRE(r.ok());
      CHECK(r.stats.sourcePointCount == 0);
      CHECK(r.stats.loadedPointCount == 0);
      CHECK(r.stats.sourceBounds.empty());
      CHECK(r.stats.robustBounds.empty());
      CHECK(r.indexMap.displayCount() == 0);
    }
    {  // single point at UTM scale
      const PcdSpec spec = makeSpec(format, 8, combo, 1, 1);
      ReferenceCloud ref;
      ref.base = {500000.0, 3500000.0, 50.0};
      const auto path = dir.file("s" + std::to_string(files++) + ".pcd");
      writePcd(path, spec, ref.valueFn(spec));
      DisplayBuffers buffers;
      const DecodeResult r = decodeFile(path, buffers);
      REQUIRE(r.ok());
      CHECK(r.stats.loadedPointCount == 1);
      CHECK(r.stats.origin.x == ref.xyz(0).x);
      CHECK(buffers.positions[0].x == 0.0f);
      CHECK(r.stats.sourceBounds.min.y == r.stats.sourceBounds.max.y);
      CHECK(r.indexMap.sourceRecord(0) == 0);
    }
    {  // every point invalid: handled like an empty cloud
      const PcdSpec spec = makeSpec(format, 4, combo, 77, 1);
      const auto path = dir.file("n" + std::to_string(files++) + ".pcd");
      writePcd(path, spec, [&](uint64_t, size_t f, uint32_t) {
        return spec.fields[f].name == "intensity" ? 1.0 : std::numeric_limits<double>::quiet_NaN();
      });
      DisplayBuffers buffers;
      const DecodeResult r = decodeFile(path, buffers);
      REQUIRE(r.ok());
      const PcdSpec emptySpec = makeSpec(format, 4, combo, 0, 1);
      const auto emptyPath = dir.file("e" + std::to_string(files++) + ".pcd");
      writePcd(emptyPath, emptySpec, ReferenceCloud().valueFn(emptySpec));
      DisplayBuffers emptyBuffers;
      const DecodeResult e = decodeFile(emptyPath, emptyBuffers);
      REQUIRE(e.ok());

      CHECK(r.stats.sourcePointCount == 77);
      CHECK(r.stats.validPointCount == 0);
      CHECK(r.stats.loadedPointCount == e.stats.loadedPointCount);
      CHECK(r.indexMap.displayCount() == 0);
      CHECK(r.stats.origin.x == e.stats.origin.x);
      CHECK(r.stats.origin.y == e.stats.origin.y);
      CHECK(r.stats.origin.z == e.stats.origin.z);
      CHECK(r.stats.sourceBounds.empty());
      CHECK(r.stats.loadedBounds.empty());
      CHECK(r.stats.robustBounds.empty());
      CHECK(r.stats.principalYaw.has_value() == e.stats.principalYaw.has_value());
      CHECK(r.stats.intensityLo.has_value() == e.stats.intensityLo.has_value());
      CHECK(r.stats.maxLocalHorizontal == e.stats.maxLocalHorizontal);
      CHECK(r.stats.maxLocalVertical == e.stats.maxLocalVertical);
      CHECK(r.stats.maxLocalMetres == e.stats.maxLocalMetres);
      CHECK(r.stats.sourceQuantization == e.stats.sourceQuantization);
    }
  }
}

TEST_CASE("Bytes after the data are accepted silently", "[pcd][decode]") {
  // PCL pads files to the page size, which differs between systems (4, 16 or
  // 64 KB on aarch64 Linux); any length must work, without a warning.
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;
  SplitMix64 rng(5);
  int files = 0;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    const PcdSpec spec = makeSpec(format, 4, combos()[6], 777, 1);  // rgba + label
    const std::string data = buildPcd(spec, ref.valueFn(spec));
    for (size_t extra : {size_t{1}, size_t{3}, size_t{4095}, size_t{4097}, size_t{12345}, size_t{65537}}) {
      for (bool zeros : {true, false}) {
        CAPTURE(formatName(format), extra, zeros);
        std::string trailing(extra, '\0');
        if (!zeros) {
          for (char& c : trailing) c = static_cast<char>(rng.next());
        }
        const auto path = dir.file("t" + std::to_string(files++) + ".pcd");
        writeBytes(path, data + trailing);
        for (size_t chunk : {size_t{333}, kDefaultChunkBytes}) {
          DecodeOptions options;
          options.chunkBytes = chunk;
          PcdHeader header;
          DisplayBuffers buffers;
          const DecodeResult r = decodeFile(path, buffers, options, &header);
          REQUIRE(r.ok());
          CHECK(header.warnings.empty());
          checkAgainstReference(header, r, buffers, ref, true);
        }
      }
    }
  }
}

TEST_CASE("Block shuffle: deterministic, partial block last, same order for every buffer", "[pcd][shuffle]") {
  TempDir dir;
  ReferenceCloud ref;
  const PcdSpec spec = makeSpec(PcdDataFormat::Binary, 4, combos()[6], 5000, 1);  // rgba + label
  const auto path = dir.file("shuffle.pcd");
  writePcd(path, spec, ref.valueFn(spec));

  DisplayBuffers a, b, plain;
  PcdHeader header;
  const DecodeResult ra = decodeFile(path, a, {}, &header);
  const DecodeResult rb = decodeFile(path, b);
  DecodeOptions noShuffle;
  noShuffle.shuffleBlocks = false;
  const DecodeResult rp = decodeFile(path, plain, noShuffle);
  REQUIRE(ra.ok());
  REQUIRE(rb.ok());
  REQUIRE(rp.ok());

  // Same seed (file size) -> same order.
  CHECK(std::memcmp(a.positions.data(), b.positions.data(), a.positions.size() * sizeof(PackedPosition)) == 0);
  CHECK(ra.indexMap.blockOrder() == rb.indexMap.blockOrder());
  // Without the shuffle the display order is the file order.
  for (uint64_t d = 0; d < 5000; d += 97) CHECK(rp.indexMap.sourceRecord(d) == d);
  // With it, the prefix comes from all over the file.
  std::set<uint64_t> firstBlocks;
  for (uint64_t d = 0; d < 32 * 20; d += 32) firstBlocks.insert(ra.indexMap.sourceRecord(d) / 32);
  CHECK(*firstBlocks.rbegin() > 40);
  CHECK(ra.indexMap.blockOrder() != rp.indexMap.blockOrder());
  // 5000 = 156 * 32 + 8: the partial block is the last one shown.
  CHECK(ra.indexMap.blockOrder().back() == 156);
  CHECK(ra.indexMap.sourceRecord(4999) == 4999);
  // Every attribute buffer follows the same permutation.
  checkAgainstReference(header, ra, a, ref, true);
}

TEST_CASE("Blocks are written in place and invalid points are compacted stably", "[pcd][shuffle]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;  // 30% of the records are dropped
  const PcdSpec spec = makeSpec(PcdDataFormat::Binary, 4, combos()[1], 4000, 1);
  const auto path = dir.file("compact.pcd");
  writePcd(path, spec, ref.valueFn(spec));
  DisplayBuffers buffers;
  PcdHeader header;
  const DecodeResult r = decodeFile(path, buffers, {}, &header);
  checkAgainstReference(header, r, buffers, ref, true);
  // Stable: within one block the records stay in file order.
  for (uint64_t d = 1; d < r.stats.loadedPointCount; ++d) {
    const uint64_t prev = r.indexMap.sourceRecord(d - 1), cur = r.indexMap.sourceRecord(d);
    if (prev / 32 == cur / 32) CHECK(cur > prev);
  }
  // Index map: 12 bytes per loaded block.
  CHECK(r.indexMap.memoryBytes() == (r.indexMap.loadedBlockCount() * 3 + 1) * sizeof(uint32_t));
}

TEST_CASE("Over-budget files load a random subset of whole blocks", "[pcd][subset]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    CAPTURE(formatName(format));
    const PcdSpec spec = makeSpec(format, 4, combos()[1], 3000, 1);
    const auto path = dir.file(std::string("subset_") + formatName(format) + ".pcd");
    writePcd(path, spec, ref.valueFn(spec));

    DecodeOptions options;
    options.maxLoadedPoints = 1000;
    DisplayBuffers buffers;
    PcdHeader header;
    const DecodeResult r = decodeFile(path, buffers, options, &header);
    REQUIRE(r.ok());
    CHECK(r.plan.subset);
    CHECK(r.plan.capacity == 992);  // 31 whole blocks
    CHECK(r.indexMap.loadedBlockCount() == 31);
    CHECK(r.stats.loadedPointCount <= 992);
    CHECK(r.stats.loadedPointCount > 600);
    checkAgainstReference(header, r, buffers, ref, false);

    // The source bounds still cover every valid point.
    Bounds3d all;
    for (uint64_t i = 0; i < 3000; ++i) {
      if (ref.valid(i)) all.extend(ref.xyz(i));
    }
    CHECK(r.stats.sourceBounds.min.x == all.min.x);
    CHECK(r.stats.sourceBounds.max.y == all.max.y);
    CHECK(r.stats.validPointCount == 2100);
    // The loaded part is a subset of the source.
    CHECK(r.stats.loadedBounds.min.x >= all.min.x);
    CHECK(r.stats.loadedBounds.max.y <= all.max.y);
    // The partial last block is never part of a subset.
    for (uint32_t block : r.indexMap.blockOrder()) CHECK(block < 3000 / 32);
  }
}

TEST_CASE("Decoding with GpuAllocator memory and building a RenderCloud", "[pcd][decode]") {
  TempDir dir;
  ReferenceCloud ref;
  const PcdSpec spec = makeSpec(PcdDataFormat::BinaryCompressed, 8, combos()[6], 700, 1);
  const auto path = dir.file("alloc.pcd");
  writePcd(path, spec, ref.valueFn(spec));

  CloudHeader header;
  REQUIRE(readCloudHeader(path, header).ok());
  const DecodePlan plan = planDecode(header);
  REQUIRE(plan.rgba);
  REQUIRE(plan.label);
  REQUIRE_FALSE(plan.intensity);

  HeapAllocator heap;
  const Allocation positions = heap.allocate(plan.capacity * sizeof(PackedPosition), AllocationKind::Positions);
  const Allocation rgba = heap.allocate(plan.capacity * sizeof(Rgba8), AllocationKind::Rgba);
  const Allocation label = heap.allocate(plan.capacity * sizeof(LabelValue), AllocationKind::Label);
  DecodeTarget target;
  target.capacity = plan.capacity;
  target.positions = static_cast<PackedPosition*>(positions.cpuPtr);
  target.rgba = static_cast<Rgba8*>(rgba.cpuPtr);
  target.label = static_cast<LabelValue*>(label.cpuPtr);
  DecodeResult r = decodeCloud(path, header, target, {}, nullptr);
  REQUIRE(r.ok());

  RenderCloud cloud;
  cloud.positions = positions.id;
  cloud.rgba = rgba.id;
  cloud.label = label.id;
  cloud.pointCount = r.stats.loadedPointCount;
  cloud.stats = r.stats;
  cloud.indexMap = std::move(r.indexMap);
  CHECK(cloud.pointCount == 700);
  const auto* p = static_cast<const PackedPosition*>(heap.data(cloud.positions));
  const uint64_t rec = cloud.indexMap.sourceRecord(123);
  CHECK(cloud.origin().x + p[123].x == ref.xyz(rec).x);
  CHECK(static_cast<const LabelValue*>(heap.data(cloud.label))[123] == refLabel(rec));
  CHECK(estimateDecodePeakBytes(header, plan) >= plan.capacity * plan.displayBytesPerPoint());
  heap.release(positions.id);
  heap.release(rgba.id);
  heap.release(label.id);
  CHECK(heap.liveBytes() == 0);
}
