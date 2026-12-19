// Index map and Dataset (SPEC 8.2, SPEC 10 index mapping): display points map
// back to source records, and the source can be re-read at full precision.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "data/Dataset.hpp"
#include "data/IndexMap.hpp"
#include "data/Random.hpp"
#include "io/CloudDecoder.hpp"
#include "pointloom/data/Stats.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

TEST_CASE("IndexMap maps display indices through the block order and masks", "[indexmap]") {
  // Source: 70 records = blocks 0, 1 (full) and 2 (6 records).
  // Display order: block 1 (records 32..63, all valid), block 0 (only 0, 5, 31),
  // block 2 (records 64, 69).
  const IndexMap map(70, {1, 0, 2}, {0xFFFFFFFFu, (1u << 0) | (1u << 5) | (1u << 31), (1u << 0) | (1u << 5)});
  CHECK(map.displayCount() == 37);
  CHECK(map.loadedBlockCount() == 3);
  CHECK(map.sourceRecord(0) == 32);
  CHECK(map.sourceRecord(31) == 63);
  CHECK(map.sourceRecord(32) == 0);
  CHECK(map.sourceRecord(33) == 5);
  CHECK(map.sourceRecord(34) == 31);
  CHECK(map.sourceRecord(35) == 64);
  CHECK(map.sourceRecord(36) == 69);
  CHECK(map.sourceRecord(37) == 70);  // out of range
  CHECK(map.memoryBytes() == (3 + 3 + 4) * sizeof(uint32_t));
  CHECK(IndexMap().displayCount() == 0);
}

TEST_CASE("Display points map to the source records read back through the Dataset", "[indexmap][dataset]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;
  ref.base = {500000.0, 3500000.0, 50.0};
  int files = 0;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    for (uint64_t maxPoints : {UINT64_MAX, uint64_t{2000}}) {
      CAPTURE(static_cast<int>(format), maxPoints);
      PcdSpec spec;
      spec.format = format;
      spec.width = 100;
      spec.height = 61;  // organized, 6100 records
      spec.fields = {{"x", 'F', 8, 1}, {"y", 'F', 8, 1}, {"z", 'F', 8, 1}, {"intensity", 'U', 1, 1}};
      const auto path = dir.file("map" + std::to_string(files++) + ".pcd");
      writePcd(path, spec, ref.valueFn(spec));

      PcdHeader header;
      DisplayBuffers buffers;
      DecodeOptions options;
      options.maxLoadedPoints = maxPoints;
      const DecodeResult r = decodeFile(path, buffers, options, &header);
      REQUIRE(r.ok());
      const Dataset dataset(path, io::CloudHeader::fromPcd(header), r.stats.sourceQuantization);
      CHECK(dataset.sourcePointCount() == 6100);

      // Random display points -> source records (sorted, unique) -> positions.
      SplitMix64 rng(17);
      std::vector<uint64_t> display;
      for (int k = 0; k < 400; ++k) display.push_back(rng.next() % r.stats.loadedPointCount);
      std::sort(display.begin(), display.end());
      display.erase(std::unique(display.begin(), display.end()), display.end());
      std::vector<std::pair<uint64_t, uint64_t>> pairs;  // record, display
      for (uint64_t d : display) pairs.emplace_back(r.indexMap.sourceRecord(d), d);
      std::sort(pairs.begin(), pairs.end());
      std::vector<uint64_t> records;
      for (const auto& p : pairs) records.push_back(p.first);

      std::vector<Vec3d> source;
      REQUIRE(dataset.readPositions(records, source).ok());
      for (size_t k = 0; k < pairs.size(); ++k) {
        const uint64_t rec = pairs[k].first;
        REQUIRE(ref.valid(rec));
        CHECK(source[k].x == ref.xyz(rec).x);  // full precision from the source
        const PackedPosition& p = buffers.positions[pairs[k].second];
        CHECK(std::fabs(r.stats.origin.y + p.y - source[k].y) <= float32Spacing(32.0));
        CHECK(std::fabs(r.stats.origin.z + p.z - source[k].z) <= float32Spacing(32.0));
      }
    }
  }
}

TEST_CASE("Dataset re-reads any field at full precision", "[dataset]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;
  for (PcdDataFormat format : {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed}) {
    CAPTURE(static_cast<int>(format));
    PcdSpec spec;
    spec.format = format;
    spec.width = 777;
    spec.fields = {{"x", 'F', 4, 1},      {"y", 'F', 4, 1},         {"z", 'F', 4, 1},
                   {"_", 'U', 1, 4},      {"normal", 'F', 4, 3},    {"timestamp", 'F', 8, 1},
                   {"intensity", 'U', 2, 1}};
    const auto path = dir.file("fields.pcd");
    writePcd(path, spec, ref.valueFn(spec));
    PcdHeader header;
    REQUIRE(readPcdHeader(path, header).ok());
    const Dataset dataset(path, io::CloudHeader::fromPcd(header), 0.0);

    std::vector<double> values(dataset.sourcePointCount());
    REQUIRE(dataset.readFieldAsDouble(6, 0, values.data()).ok());
    for (uint64_t i = 0; i < 777; i += 13) CHECK(values[i] == refIntensity(i));
    REQUIRE(dataset.readFieldAsDouble(5, 0, values.data()).ok());
    for (uint64_t i = 0; i < 777; i += 13) CHECK(values[i] == 1700000000.0 + 0.5 * static_cast<double>(i));
    REQUIRE(dataset.readFieldAsDouble(4, 2, values.data()).ok());  // third normal element
    for (uint64_t i = 0; i < 777; i += 13) CHECK(values[i] == 0.125 * static_cast<double>(i % 8));
    REQUIRE(dataset.readFieldAsDouble(0, 0, values.data()).ok());
    CHECK(std::isnan(values[3]));  // invalid points are still there in the source
    CHECK(values[4] == refX(4));

    CHECK(dataset.readFieldAsDouble(3, 0, values.data()).code == ReadErrorCode::Internal);  // padding
    CHECK(dataset.readFieldAsDouble(4, 3, values.data()).code == ReadErrorCode::Internal);  // no 4th element
    CHECK(dataset.readFieldAsDouble(99, 0, values.data()).code == ReadErrorCode::Internal);

    std::atomic<bool> cancel{true};
    ReadControl control;
    control.cancel = &cancel;
    CHECK(dataset.readFieldAsDouble(6, 0, values.data(), control).code == ReadErrorCode::Cancelled);

    // Rewritten since the header was read: stale, never mixed data.
    writePcd(path, spec, ref.valueFn(spec));
    bumpModificationTime(path);
    CHECK(dataset.readFieldAsDouble(6, 0, values.data()).code == ReadErrorCode::Stale);
    std::vector<Vec3d> positions;
    CHECK(dataset.readPositions({1, 2}, positions).code == ReadErrorCode::Stale);
    SourcePointRecord staleRec;
    CHECK(dataset.readPointRecord(4, staleRec).code == ReadErrorCode::Stale);
  }
}

TEST_CASE("Dataset::readPointRecord returns full-precision XYZ and custom fields across formats",
          "[dataset][pick]") {
  TempDir dir;
  ReferenceCloud ref;
  for (PcdDataFormat format : {PcdDataFormat::Binary, PcdDataFormat::Ascii, PcdDataFormat::BinaryCompressed}) {
    PcdSpec spec;
    spec.format = format;
    spec.width = 64;
    spec.fields = {{"x", 'F', 4, 1},      {"y", 'F', 4, 1},      {"z", 'F', 4, 1},
                   {"_", 'U', 1, 4},      {"normal", 'F', 4, 3}, {"timestamp", 'F', 8, 1},
                   {"intensity", 'U', 2, 1}};
    const auto path = dir.file("point_record.pcd");
    writePcd(path, spec, ref.valueFn(spec));
    PcdHeader header;
    REQUIRE(readPcdHeader(path, header).ok());
    const Dataset dataset(path, io::CloudHeader::fromPcd(header), 0.0);

    SourcePointRecord rec;
    REQUIRE(dataset.readPointRecord(17, rec).ok());
    CHECK(rec.recordIndex == 17);
    CHECK(rec.position.x == Catch::Approx(refX(17)));
    CHECK(rec.position.y == Catch::Approx(refY(17)));
    CHECK(rec.position.z == Catch::Approx(refZ(17)));
    REQUIRE(rec.hasIntensity);
    CHECK(rec.intensity == Catch::Approx(refIntensity(17)));
    REQUIRE(rec.fields.size() == 2);
    CHECK(rec.fields[0].name == "normal");
    REQUIRE(rec.fields[0].floats.size() == 3);
    CHECK(rec.fields[0].floats[2] == Catch::Approx(0.125 * static_cast<double>(17 % 8)));
    CHECK(rec.fields[1].name == "timestamp");
    REQUIRE(rec.fields[1].floats.size() == 1);
    CHECK(rec.fields[1].floats[0] == Catch::Approx(1700000000.0 + 0.5 * 17.0));
  }
}
