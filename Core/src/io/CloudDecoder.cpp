#include "io/CloudDecoder.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <numeric>
#include <utility>

#include "data/LabelHistogram.hpp"
#include "data/Random.hpp"
#include "pointloom/data/Stats.hpp"

namespace pointloom::io {
namespace {

constexpr uint32_t kBlock = IndexMap::kBlockSize;
constexpr uint32_t kNotLoaded = 0xFFFFFFFFu;
constexpr uint64_t kNoSlot = ~uint64_t{0};

double seconds(const Clock* clock) noexcept { return clock != nullptr ? clock->nowSeconds() : 0.0; }

/// Uniform in [0, bound) without modulo bias, identical on every platform.
uint64_t boundedRandom(SplitMix64& rng, uint64_t bound) noexcept {
  const uint64_t threshold = (0 - bound) % bound;  // 2^64 mod bound
  for (;;) {
    const uint64_t r = rng.next();
    if (r >= threshold) return r % bound;
  }
}

/// The shared decoding back end (SPEC 8.1, reader layering): takes record batches
/// from any format and writes the display buffers in block-shuffled order,
/// then compacts them, builds the index map and the statistics.
class DisplayBuilder {
 public:
  DisplayBuilder(const CloudHeader& header, const DecodePlan& plan, const DecodeTarget& target, bool shuffle)
      : h_(header), L_(header.layout), plan_(plan), t_(target) {
    const uint64_t n = L_.pointCount;
    const uint64_t fullBlocks = n / kBlock;
    hasPartialBlock_ = n % kBlock != 0;

    std::vector<uint32_t> order;
    if (shuffle) {
      order = shuffledBlockOrder(fullBlocks, blockShuffleSeed(L_.revision.size));
    } else {
      order.resize(static_cast<size_t>(fullBlocks));
      std::iota(order.begin(), order.end(), 0u);
    }
    // The partial last block stays last, so a full load has no gaps; a subset
    // takes whole blocks only.
    if (!plan.subset) {
      if (hasPartialBlock_) order.push_back(static_cast<uint32_t>(fullBlocks));
    } else {
      order.resize(static_cast<size_t>(plan.loadedBlockCount));
    }
    blockOrder_ = std::move(order);
    masks_.assign(blockOrder_.size(), 0u);
    blockToRank_.assign(static_cast<size_t>(plan.blockCount), kNotLoaded);
    for (size_t r = 0; r < blockOrder_.size(); ++r) blockToRank_[blockOrder_[r]] = static_cast<uint32_t>(r);

    const auto view = [&](int field) { return field >= 0 ? L_.fields[static_cast<size_t>(field)].type : ScalarType::Float32; };
    xt_ = view(L_.x);
    yt_ = view(L_.y);
    zt_ = view(L_.z);
    scale_[0] = header.scale.x;
    scale_[1] = header.scale.y;
    scale_[2] = header.scale.z;
    offset_[0] = header.offset.x;
    offset_[1] = header.offset.y;
    offset_[2] = header.offset.z;
    writeIntensity_ = t_.intensity != nullptr && L_.hasIntensity();
    writeColor_ = t_.rgba != nullptr && L_.hasColor();
    writeLabel_ = t_.label != nullptr && L_.hasLabel();
    if (writeIntensity_) it_ = view(L_.intensity);
    if (writeLabel_) {
      lt_ = view(L_.label);
      labels_ = std::make_unique<LabelHistogram>();
    }
    pending_.reserve(static_cast<size_t>(std::min<uint64_t>(n, kOriginSampleSize)));
  }

  void consume(const RecordBatch& b) {
    // Common layouts get a loop without per-value type dispatch.
    if (xt_ == yt_ && yt_ == zt_) {
      if (!h_.scaled && xt_ == ScalarType::Float32) {
        consumeWith<false>(b, [](const uint8_t* p, ScalarType, int) { return static_cast<double>(loadUnaligned<float>(p)); });
        return;
      }
      if (!h_.scaled && xt_ == ScalarType::Float64) {
        consumeWith<false>(b, [](const uint8_t* p, ScalarType, int) { return loadUnaligned<double>(p); });
        return;
      }
      if (h_.scaled && xt_ == ScalarType::Int32) {  // LAS
        consumeWith<true>(b, [this](const uint8_t* p, ScalarType, int axis) {
          return static_cast<double>(loadUnaligned<int32_t>(p)) * scale_[axis] + offset_[axis];
        });
        return;
      }
    }
    if (h_.scaled) {
      consumeWith<true>(b, [this](const uint8_t* p, ScalarType t, int axis) {
        return loadAsDouble(p, t) * scale_[axis] + offset_[axis];
      });
      return;
    }
    consumeWith<false>(b, [](const uint8_t* p, ScalarType t, int) { return loadAsDouble(p, t); });
  }

  /// Origin for clouds with fewer valid points than the sample, compaction,
  /// index map and sample statistics.
  void finish(DecodeResult& out, const Clock* clock) {
    // Small clouds (fewer valid points than the origin sample) write their
    // positions here, so this still counts as decoding.
    const double tOrigin = seconds(clock);
    if (!originKnown_) resolveOrigin();
    const double t0 = seconds(clock);
    out.timings.decodeMs += (t0 - tOrigin) * 1000.0;

    uint64_t loaded = 0;
    for (uint32_t m : masks_) loaded += static_cast<uint64_t>(std::popcount(m));
    if (loaded != plan_.capacity) compact();
    out.indexMap = IndexMap(L_.pointCount, std::move(blockOrder_), std::move(masks_));
    const double t1 = seconds(clock);
    out.timings.shuffleMs += (t1 - t0) * 1000.0;

    CloudStats& s = out.stats;
    s.origin = origin_;
    s.sourceBounds = sourceBounds_;
    s.loadedBounds = plan_.subset ? loadedBounds_ : sourceBounds_;
    // max |x - origin| over the loaded points is reached at their bounds;
    // x / y and z apart, since their units can differ.
    if (!s.loadedBounds.empty() && loaded > 0) {
      const Bounds3d& lb = s.loadedBounds;
      s.maxLocalHorizontal = std::max({std::fabs(lb.min.x - origin_.x), std::fabs(lb.max.x - origin_.x),
                                       std::fabs(lb.min.y - origin_.y), std::fabs(lb.max.y - origin_.y)});
      s.maxLocalVertical = std::max(std::fabs(lb.min.z - origin_.z), std::fabs(lb.max.z - origin_.z));
      s.maxLocalMetres = std::max(s.maxLocalHorizontal * h_.crs.horizontal.metresPerUnit,
                                  s.maxLocalVertical * h_.crs.vertical.metresPerUnit);
    }
    s.sourcePointCount = L_.pointCount;
    s.validPointCount = valid_;
    s.loadedPointCount = loaded;
    s.withheldPointCount = withheld_;
    s.sourceQuantization = sourceQuantizationMetres(h_, sourceBounds_);
    if (labels_) {
      s.labelCounts = labels_->counts();
      s.untrackedLabelPoints = labels_->untracked();
    }

    // The display prefix is a block-random sample of the cloud.
    const auto sampleSize = static_cast<size_t>(std::min<uint64_t>(loaded, kStatsSampleSize));
    if (sampleSize > 0 && t_.positions != nullptr) {
      std::vector<Vec3d> sample(sampleSize);
      for (size_t i = 0; i < sampleSize; ++i) {
        const PackedPosition& p = t_.positions[i];
        sample[i] = Vec3d{origin_.x + p.x, origin_.y + p.y, origin_.z + p.z};
      }
      s.robustBounds = quantileBounds(sample);
      s.principalYaw = principalXYDirection(sample);
    }
    if (sampleSize > 0 && writeIntensity_) {
      std::vector<double> values(t_.intensity, t_.intensity + sampleSize);
      if (const auto range = quantileRange(values, 0.02, 0.98)) {
        s.intensityLo = range->lo;
        s.intensityHi = range->hi;
      }
    }
    out.timings.statsMs += (seconds(clock) - t1) * 1000.0;
  }

 private:
  struct Pending {
    uint64_t slot;
    double x, y, z;
  };

  /// kLas: the withheld count, 16-bit colours and the label mask (LAS only;
  /// compiled out of the PCD loops).
  template <bool kLas, typename Load>
  void consumeWith(const RecordBatch& b, Load load) {
    const FieldView xv = b.fields[static_cast<size_t>(L_.x)];
    const FieldView yv = b.fields[static_cast<size_t>(L_.y)];
    const FieldView zv = b.fields[static_cast<size_t>(L_.z)];
    // Locals: the buffer writes below could alias header members, which
    // would otherwise be reloaded for every point.
    const int withheldField = h_.withheldField;
    const uint8_t withheldMask = h_.withheldMask;
    const LabelValue labelMask = h_.labelMask;
    const bool rgb16 = writeColor_ && L_.colorSource == ColorSource::Rgb16;
    for (size_t k = 0; k < b.count; ++k) {
      const double x = load(xv.base + k * xv.stride, xt_, 0);
      const double y = load(yv.base + k * yv.stride, yt_, 1);
      const double z = load(zv.base + k * zv.stride, zt_, 2);
      if (!(std::isfinite(x) && std::isfinite(y) && std::isfinite(z))) continue;  // stays a gap
      ++valid_;
      sourceBounds_.extend({x, y, z});
      if (kLas && withheldField >= 0 && (*b.at(withheldField, k) & withheldMask) != 0) ++withheld_;

      const uint64_t record = b.first + k;
      const uint32_t rank = blockToRank_[static_cast<size_t>(record / kBlock)];
      uint64_t slot = kNoSlot;
      if (rank != kNotLoaded) {
        const auto offset = static_cast<uint32_t>(record % kBlock);
        slot = uint64_t{rank} * kBlock + offset;
        masks_[rank] |= 1u << offset;
        writeAttributes(slot, b, k);
      }
      if (kLas && rgb16) writeRgb16(slot, b, k);
      if (writeLabel_) {
        // Counted for every valid point, loaded or not (the legend's counts).
        LabelValue label = loadAsLabel(b.at(L_.label, k), lt_);
        if (kLas) label &= labelMask;
        labels_->add(label);
        if (slot != kNoSlot) t_.label[slot] = label;
      }
      if (!originKnown_) {
        pending_.push_back(Pending{slot, x, y, z});
        if (pending_.size() >= kOriginSampleSize) resolveOrigin();
      } else if (slot != kNoSlot) {
        writePosition(slot, x, y, z);
      }
    }
  }

  void writeAttributes(uint64_t slot, const RecordBatch& b, size_t k) {
    if (writeIntensity_) {
      const uint8_t* p = b.at(L_.intensity, k);
      t_.intensity[slot] = it_ == ScalarType::Float32 ? loadUnaligned<float>(p)
                                                      : static_cast<IntensityValue>(loadAsDouble(p, it_));
    }
    if (writeColor_) {
      switch (L_.colorSource) {
        case ColorSource::Rgba: t_.rgba[slot] = unpackArgb(loadUnaligned<uint32_t>(b.at(L_.color, k)), true); break;
        case ColorSource::Rgb: t_.rgba[slot] = unpackArgb(loadUnaligned<uint32_t>(b.at(L_.color, k)), false); break;
        case ColorSource::SeparateRgb:
          t_.rgba[slot] = Rgba8{*b.at(L_.red, k), *b.at(L_.green, k), *b.at(L_.blue, k), 255};
          break;
        case ColorSource::Rgb16:  // writeRgb16(): every valid point takes part in the 8 / 16-bit decision
        case ColorSource::None: break;
      }
    }
  }

  /// LAS colours (SPEC 8.1): 16-bit channels that often hold 8-bit values.
  /// The low byte is written until a value above 255 shows up; then the
  /// colours written so far are cleared (their high byte is 0, exactly what
  /// 16-bit values <= 255 give) and every colour takes the high byte.
  void writeRgb16(uint64_t slot, const RecordBatch& b, size_t k) {
    const uint16_t r = loadUnaligned<uint16_t>(b.at(L_.red, k));
    const uint16_t g = loadUnaligned<uint16_t>(b.at(L_.green, k));
    const uint16_t bl = loadUnaligned<uint16_t>(b.at(L_.blue, k));
    if (!wideColor_ && (r | g | bl) > 255) {
      wideColor_ = true;
      for (uint64_t i = 0; i < plan_.capacity; ++i) {
        Rgba8& c = t_.rgba[i];
        c.r = c.g = c.b = 0;
      }
    }
    if (slot == kNoSlot) return;
    const int shift = wideColor_ ? 8 : 0;
    t_.rgba[slot] = Rgba8{static_cast<uint8_t>(r >> shift), static_cast<uint8_t>(g >> shift),
                          static_cast<uint8_t>(bl >> shift), 255};
  }

  void writePosition(uint64_t slot, double x, double y, double z) {
    const double lx = x - origin_.x;
    const double ly = y - origin_.y;
    const double lz = z - origin_.z;
    t_.positions[slot] = PackedPosition{static_cast<float>(lx), static_cast<float>(ly), static_cast<float>(lz)};
    // A full load shows every valid point: the loaded bounds are the source bounds.
    if (plan_.subset) loadedBounds_.extend({x, y, z});
  }

  void resolveOrigin() {
    if (!pending_.empty()) {
      std::vector<double> xyz(pending_.size() * 3);
      for (size_t i = 0; i < pending_.size(); ++i) {
        xyz[3 * i] = pending_[i].x;
        xyz[3 * i + 1] = pending_[i].y;
        xyz[3 * i + 2] = pending_[i].z;
      }
      origin_ = medianOrigin(xyz.data(), pending_.size());
    }
    originKnown_ = true;
    for (const Pending& p : pending_) {
      if (p.slot != kNoSlot) writePosition(p.slot, p.x, p.y, p.z);
    }
    std::vector<Pending>().swap(pending_);
  }

  uint32_t blockLength(size_t rank) const noexcept {
    if (hasPartialBlock_ && blockOrder_[rank] == L_.pointCount / kBlock) {
      return static_cast<uint32_t>(L_.pointCount % kBlock);
    }
    return kBlock;
  }

  void move(uint64_t from, uint64_t to, uint64_t count) {
    if (from == to || count == 0) return;
    const auto n = static_cast<size_t>(count);
    std::memmove(t_.positions + to, t_.positions + from, n * sizeof(PackedPosition));
    if (writeIntensity_) std::memmove(t_.intensity + to, t_.intensity + from, n * sizeof(IntensityValue));
    if (writeColor_) std::memmove(t_.rgba + to, t_.rgba + from, n * sizeof(Rgba8));
    if (writeLabel_) std::memmove(t_.label + to, t_.label + from, n * sizeof(LabelValue));
  }

  /// Stable forward compaction in display order; one mask drives every buffer.
  void compact() {
    uint64_t write = 0;
    for (size_t r = 0; r < blockOrder_.size(); ++r) {
      const uint64_t base = uint64_t{r} * kBlock;
      const uint32_t len = blockLength(r);
      const uint32_t full = len == kBlock ? 0xFFFFFFFFu : ((1u << len) - 1u);
      uint32_t mask = masks_[r];
      if (mask == full) {
        move(base, write, len);
        write += len;
        continue;
      }
      while (mask != 0) {
        const int offset = std::countr_zero(mask);
        const int run = std::countr_one(mask >> offset);
        move(base + static_cast<uint64_t>(offset), write, static_cast<uint64_t>(run));
        write += static_cast<uint64_t>(run);
        mask &= ~static_cast<uint32_t>(((uint64_t{1} << run) - 1u) << offset);
      }
    }
  }

  const CloudHeader& h_;
  const PcdHeader& L_;  // the record layout
  DecodePlan plan_;
  DecodeTarget t_;
  bool hasPartialBlock_ = false;
  std::vector<uint32_t> blockOrder_;   // rank -> source block
  std::vector<uint32_t> masks_;        // rank -> records present
  std::vector<uint32_t> blockToRank_;  // source block -> rank or kNotLoaded
  ScalarType xt_ = ScalarType::Float32, yt_ = ScalarType::Float32, zt_ = ScalarType::Float32;
  ScalarType it_ = ScalarType::Float32, lt_ = ScalarType::UInt32;
  double scale_[3] = {1.0, 1.0, 1.0};
  double offset_[3] = {0.0, 0.0, 0.0};
  bool writeIntensity_ = false, writeColor_ = false, writeLabel_ = false;
  bool wideColor_ = false;  // Rgb16: a channel value above 255 was seen
 public:
  bool wideColor() const noexcept { return wideColor_; }
 private:

  std::unique_ptr<LabelHistogram> labels_;  // when labels are decoded
  std::vector<Pending> pending_;
  bool originKnown_ = false;
  Vec3d origin_;
  Bounds3d sourceBounds_;
  Bounds3d loadedBounds_;  // subset loads only
  uint64_t valid_ = 0;
  uint64_t withheld_ = 0;
};

}  // namespace

DecodePlan planDecode(const CloudHeader& header, uint64_t maxLoadedPoints) noexcept {
  DecodePlan p;
  const uint64_t n = header.pointCount();
  p.sourcePointCount = n;
  p.blockCount = (n + kBlock - 1) / kBlock;
  if (maxLoadedPoints >= n) {
    p.loadedBlockCount = p.blockCount;
    p.capacity = n;
  } else {
    p.subset = true;
    p.loadedBlockCount = std::min(n / kBlock, maxLoadedPoints / kBlock);
    p.capacity = p.loadedBlockCount * kBlock;
  }
  p.intensity = header.hasIntensity();
  p.rgba = header.hasColor();
  p.label = header.hasLabel();
  return p;
}

uint64_t blockShuffleSeed(uint64_t fileSize) noexcept {
  return SplitMix64::hash(fileSize ^ 0x506F696E74426C6Bull);  // "PointBlk"
}

std::vector<uint32_t> shuffledBlockOrder(uint64_t count, uint64_t seed) {
  std::vector<uint32_t> order(static_cast<size_t>(count));
  std::iota(order.begin(), order.end(), 0u);
  SplitMix64 rng(seed);
  for (uint64_t i = count; i > 1; --i) {
    const uint64_t j = boundedRandom(rng, i);
    std::swap(order[static_cast<size_t>(i - 1)], order[static_cast<size_t>(j)]);
  }
  return order;
}

uint64_t estimateDecodePeakBytes(const CloudHeader& cloud, const DecodePlan& plan, size_t chunkBytes) noexcept {
  const PcdHeader& header = cloud.layout;
  uint64_t bytes = plan.capacity * plan.displayBytesPerPoint();
  bytes += plan.loadedBlockCount * 3 * sizeof(uint32_t) + sizeof(uint32_t);  // index map
  bytes += plan.blockCount * sizeof(uint32_t);                               // block -> rank
  bytes += std::min(plan.sourcePointCount, kOriginSampleSize) * 56;          // origin sample + median copy
  const uint64_t sample = std::min(plan.capacity, kStatsSampleSize);
  bytes += sample * (sizeof(Vec3d) + 2 * sizeof(double));                    // statistics sample
  if (plan.label) {                                                          // label counts
    bytes += LabelHistogram::kDirectValues * sizeof(uint32_t) + LabelHistogram::kMaxSparseValues * 64;
  }
  switch (header.format) {
    case PcdDataFormat::Binary: bytes += std::max<uint64_t>(chunkBytes, header.recordBytes); break;
    case PcdDataFormat::Ascii: bytes += 2 * std::max<uint64_t>(chunkBytes, header.recordBytes); break;
    case PcdDataFormat::BinaryCompressed: bytes += uint64_t{header.compressedBytes} + header.uncompressedBytes; break;
  }
  return bytes;
}

DecodeResult decodeCloud(const std::filesystem::path& path, const CloudHeader& cloud, const DecodeTarget& target,
                         const DecodeOptions& options, const std::atomic<bool>* cancel) noexcept {
  DecodeResult out;
  if (cloud.compressed()) {
    out.error = ReadError::make(ReadErrorCode::LazUnsupported);
    return out;
  }
  const PcdHeader& header = cloud.layout;
  try {
    const Clock* clock = options.clock;
    const double tStart = seconds(clock);
    out.plan = planDecode(cloud, options.maxLoadedPoints);
    if (target.capacity < out.plan.capacity || (out.plan.capacity > 0 && target.positions == nullptr)) {
      out.error = ReadError::make(ReadErrorCode::Internal, "target");
      return out;
    }

    std::vector<bool> needed(header.fields.size(), false);
    auto need = [&](int field) {
      if (field >= 0) needed[static_cast<size_t>(field)] = true;
    };
    need(header.x);
    need(header.y);
    need(header.z);
    if (target.intensity != nullptr) need(header.intensity);
    if (target.rgba != nullptr) {
      need(header.color);
      need(header.red);
      need(header.green);
      need(header.blue);
    }
    if (target.label != nullptr) need(header.label);
    need(cloud.withheldField);

    ReadControl control;
    control.chunkBytes = options.chunkBytes;
    control.cancel = cancel;
    control.clock = clock;
    control.afterChunk = options.afterChunk;
    control.maxTemporaryBytes = options.maxTemporaryBytes;
    RecordReader reader(header, std::move(needed), std::move(control));
    if (ReadError e = reader.open(path); !e.ok()) {
      out.error = std::move(e);
      return out;
    }

    const double tOrder = seconds(clock);
    DisplayBuilder decoder(cloud, out.plan, target, options.shuffleBlocks);
    const double tLoop = seconds(clock);
    out.timings.shuffleMs = (tLoop - tOrder) * 1000.0;

    RecordBatch batch;
    while (reader.next(batch)) {
      decoder.consume(batch);
      if (options.progress != nullptr) options.progress->store(batch.first + batch.count, std::memory_order_relaxed);
    }
    if (!reader.error().ok()) {
      out.error = reader.error();
      return out;
    }
    if (ReadError e = reader.finish(); !e.ok()) {
      out.error = std::move(e);
      return out;
    }
    const double tDecoded = seconds(clock);
    if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
      out.error = ReadError::make(ReadErrorCode::Cancelled);
      return out;
    }

    out.timings.readMs = reader.ioSeconds() * 1000.0;
    out.timings.decompressMs = reader.decompressSeconds() * 1000.0;
    out.timings.decodeMs = std::max(0.0, (tDecoded - tLoop) * 1000.0 - out.timings.readMs - out.timings.decompressMs);
    decoder.finish(out, clock);
    out.wideColor = decoder.wideColor();
    out.timings.totalMs = (seconds(clock) - tStart) * 1000.0;
  } catch (const std::bad_alloc&) {
    out.error = ReadError::make(ReadErrorCode::OutOfMemory);
  } catch (...) {
    out.error = ReadError::make(ReadErrorCode::Internal);
  }
  return out;
}

}  // namespace pointloom::io
