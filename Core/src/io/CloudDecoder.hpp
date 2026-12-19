#pragma once

// Point cloud file -> display buffers (SPEC 8.1 / 8.2), for every format: the
// format-specific part is the CloudHeader and its record layout, read by the
// shared RecordReader; the rest (DisplayBuilder) is shared. Two steps, so the
// caller can size and allocate the buffers (plain memory or GpuAllocator
// memory) in between:
//
//   CloudHeader header;  readCloudHeader(path, header);      // first few KB
//   DecodePlan plan = planDecode(header, maxLoadedPoints);   // buffer sizes
//   ... allocate plan.capacity entries per attribute ...
//   DecodeResult r = decodeCloud(path, header, target, options, &cancel);
//
// Coordinate chain (ADR-002): x, y, z are read as double (LAS: int32 * scale +
// offset); the origin is the
// per-axis median of the first kOriginSampleSize valid points; each point is
// written as float(world - origin), subtracted in double.
//
// Block shuffle (ADR-021): records are grouped in blocks of 32 and the blocks
// are shuffled with a seed derived from the file size. The decoder writes each
// block straight to its shuffled position (no separate shuffle buffer), then a
// stable forward compaction drops the records whose x, y, z are not finite.
// The display order's prefix is then itself a block-random sample, which the
// robust statistics use directly.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <vector>

#include "data/CloudStats.hpp"
#include "data/IndexMap.hpp"
#include "io/CloudHeader.hpp"
#include "io/RecordReader.hpp"
#include "pointloom/Clock.hpp"
#include "pointloom/data/PointLayout.hpp"

namespace pointloom::io {

/// The origin is the per-axis median of this many leading valid points.
inline constexpr uint64_t kOriginSampleSize = 65536;
/// Robust bounds, intensity range and XY direction use this many points.
inline constexpr uint64_t kStatsSampleSize = 1000000;

struct DecodePlan {
  uint64_t sourcePointCount = 0;
  uint64_t blockCount = 0;        // ceil(N / 32)
  uint64_t loadedBlockCount = 0;  // blocks that get display slots
  uint64_t capacity = 0;          // entries to allocate per display buffer
  bool subset = false;            // only part of the blocks is loaded
  bool intensity = false;         // attributes the file provides
  bool rgba = false;
  bool label = false;

  uint64_t displayBytesPerPoint() const noexcept {
    return sizeof(PackedPosition) + (intensity ? sizeof(IntensityValue) : 0) + (rgba ? sizeof(Rgba8) : 0) +
           (label ? sizeof(LabelValue) : 0);
  }
};

/// Buffer sizes for `header`. With maxLoadedPoints < N only whole blocks are
/// loaded, chosen at random with the shuffle seed (SPEC 8.1, exceeding memory budget).
DecodePlan planDecode(const CloudHeader& header,
                      uint64_t maxLoadedPoints = std::numeric_limits<uint64_t>::max()) noexcept;

/// Where the decoder writes. Pointers are plain memory of at least `capacity`
/// entries; a null attribute pointer skips that attribute.
struct DecodeTarget {
  uint64_t capacity = 0;
  PackedPosition* positions = nullptr;
  IntensityValue* intensity = nullptr;
  Rgba8* rgba = nullptr;
  LabelValue* label = nullptr;
};

struct DecodeOptions {
  uint64_t maxLoadedPoints = std::numeric_limits<uint64_t>::max();
  /// false keeps the file order (tests and benchmarks only).
  bool shuffleBlocks = true;
  size_t chunkBytes = kDefaultChunkBytes;
  uint64_t maxTemporaryBytes = std::numeric_limits<uint64_t>::max();
  /// Times the stages (nullptr: timings stay 0).
  const Clock* clock = nullptr;
  std::function<void(uint64_t chunkIndex)> afterChunk;
  /// Source records decoded so far, for a progress indicator (may be null).
  std::atomic<uint64_t>* progress = nullptr;
};

struct DecodeTimings {
  double readMs = 0.0;        // file reads
  double decompressMs = 0.0;  // LZF (binary_compressed)
  double decodeMs = 0.0;      // parsing and writing the display buffers
  double shuffleMs = 0.0;     // block order + compaction
  double statsMs = 0.0;       // sample statistics
  double totalMs = 0.0;
};

struct DecodeResult {
  ReadError error;
  DecodePlan plan;
  CloudStats stats;
  IndexMap indexMap;
  DecodeTimings timings;
  bool wideColor = false;  // LAS Rgb16: at least one valid point had a channel > 255

  bool ok() const noexcept { return error.ok(); }
  bool cancelled() const noexcept { return error.code == ReadErrorCode::Cancelled; }
  bool stale() const noexcept { return error.code == ReadErrorCode::Stale; }
};

/// Decodes `path` into `target` (capacity >= planDecode(header, options.maxLoadedPoints).capacity).
/// Stale if the file no longer matches header.revision(); LazUnsupported for
/// compressed LAS. Never throws.
DecodeResult decodeCloud(const std::filesystem::path& path, const CloudHeader& header, const DecodeTarget& target,
                         const DecodeOptions& options, const std::atomic<bool>* cancel) noexcept;

/// Upper estimate of the memory a decode needs at its peak: display buffers,
/// index map, and the reader's temporaries (SPEC 8.4 reserves this up front).
uint64_t estimateDecodePeakBytes(const CloudHeader& header, const DecodePlan& plan,
                                 size_t chunkBytes = kDefaultChunkBytes) noexcept;

/// Seed of the block shuffle for a file of `fileSize` bytes.
uint64_t blockShuffleSeed(uint64_t fileSize) noexcept;

/// A deterministic random permutation of [0, count) (Fisher-Yates, SplitMix64).
std::vector<uint32_t> shuffledBlockOrder(uint64_t count, uint64_t seed);

}  // namespace pointloom::io
