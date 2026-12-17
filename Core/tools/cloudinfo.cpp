// cloudinfo: prints point cloud (PCD, LAS) header information, statistics and
// per-stage timings, decoding into plain memory (no GPU).
//
//   cloudinfo [options] <file-or-folder>...
//   cloudinfo --synthetic [pointCount]
//   cloudinfo --scan <folder> [--next]   (the Engine's folder scan, as the App runs it)
//
// Folders are searched recursively for *.pcd, *.las and *.laz (hidden entries are skipped) and
// end with a summary (totals, p50 / p95 per-file time, throughput).

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "data/SyntheticCloud.hpp"
#include "pointloom/Facade.hpp"
#include "pointloom/backend/EngineBackend.hpp"
#include "io/CloudDecoder.hpp"
#include "io/CloudHeader.hpp"
#include "pointloom/Clock.hpp"
#include "pointloom/data/Stats.hpp"

namespace {

namespace fs = std::filesystem;
using namespace pointloom;

struct Options {
  bool brief = false;
  bool shuffle = true;
  uint64_t maxPoints = UINT64_MAX;
  size_t chunkBytes = io::kDefaultChunkBytes;
  int repeat = 1;
};

std::string groupDigits(uint64_t v) {
  std::string s = std::to_string(v);
  for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ",");
  return s;
}

const char* formatName(io::PcdDataFormat f) {
  switch (f) {
    case io::PcdDataFormat::Ascii: return "ascii";
    case io::PcdDataFormat::Binary: return "binary";
    case io::PcdDataFormat::BinaryCompressed: return "binary_compressed";
  }
  return "?";
}

/// "binary" (PCD DATA) or "LAS 1.4" / "LAZ 1.4".
std::string formatLabel(const io::CloudHeader& h) {
  if (h.las == nullptr) return formatName(h.layout.format);
  return std::string(h.compressed() ? "LAZ " : "LAS ") + std::to_string(h.las->versionMajor) + "." +
         std::to_string(h.las->versionMinor);
}

std::string unitLabel(const io::AxisUnit& u) {
  switch (u.kind) {
    case io::UnitKind::Unspecified: return "unspecified";
    case io::UnitKind::Metre: return "m";
    case io::UnitKind::Foot: return "ft";
    case io::UnitKind::UsSurveyFoot: return "US ft";
    case io::UnitKind::Degree: return "deg";
    case io::UnitKind::Other: return u.name;
  }
  return "?";
}

const char* roleName(io::FieldRole r) {
  switch (r) {
    case io::FieldRole::None: return "";
    case io::FieldRole::Padding: return "padding";
    case io::FieldRole::X: return "x";
    case io::FieldRole::Y: return "y";
    case io::FieldRole::Z: return "z";
    case io::FieldRole::Intensity: return "intensity";
    case io::FieldRole::Rgba: return "rgba";
    case io::FieldRole::Rgb: return "rgb";
    case io::FieldRole::Red: return "red";
    case io::FieldRole::Green: return "green";
    case io::FieldRole::Blue: return "blue";
    case io::FieldRole::Label: return "label";
  }
  return "";
}

void printVec(const char* label, Vec3d v) { std::printf("  %-20s (%.4f, %.4f, %.4f)\n", label, v.x, v.y, v.z); }

void printBounds(const char* label, const Bounds3d& b) {
  if (b.empty()) {
    std::printf("  %-20s empty\n", label);
    return;
  }
  const Vec3d s = b.size();
  std::printf("  %-20s min (%.4f, %.4f, %.4f)  max (%.4f, %.4f, %.4f)  size %.3f x %.3f x %.3f\n", label, b.min.x,
              b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, s.x, s.y, s.z);
}

void printError(const io::ReadError& e) {
  std::printf("  error                %s", io::readErrorName(e.code));
  if (!e.token.empty()) std::printf("  token \"%s\"", e.token.c_str());
  if (e.line != 0) std::printf("  line %" PRIu64, e.line);
  if (e.offset != 0) std::printf("  offset %" PRIu64, e.offset);
  if (e.sysErrno != 0) std::printf("  errno %d (%s)", e.sysErrno, std::strerror(e.sysErrno));
  std::printf("\n");
}

struct FileReport {
  bool ok = false;
  uint64_t bytes = 0;
  uint64_t sourcePoints = 0;
  uint64_t loadedPoints = 0;
  double totalMs = 0.0;  // header + decode
  double quantization = 0.0;
  double maxLocal = 0.0;
};

/// Reusable plain-memory display buffers.
struct Buffers {
  std::vector<PackedPosition> positions;
  std::vector<IntensityValue> intensity;
  std::vector<Rgba8> rgba;
  std::vector<LabelValue> label;

  io::DecodeTarget target(const io::DecodePlan& plan) {
    const auto n = static_cast<size_t>(plan.capacity);
    if (positions.size() < n) positions.resize(n);
    if (plan.intensity && intensity.size() < n) intensity.resize(n);
    if (plan.rgba && rgba.size() < n) rgba.resize(n);
    if (plan.label && label.size() < n) label.resize(n);
    io::DecodeTarget t;
    t.capacity = plan.capacity;
    t.positions = positions.data();
    t.intensity = plan.intensity ? intensity.data() : nullptr;
    t.rgba = plan.rgba ? rgba.data() : nullptr;
    t.label = plan.label ? label.data() : nullptr;
    return t;
  }
};

FileReport inspectFile(const fs::path& path, const Options& opt, Buffers& buffers) {
  FileReport report;
  SteadyClock clock;
  if (!opt.brief) std::printf("%s\n", path.string().c_str());

  io::CloudHeader header;
  const double t0 = clock.nowSeconds();
  io::ReadError headerError = io::readCloudHeader(path, header);
  const double headerMs = (clock.nowSeconds() - t0) * 1000.0;
  // LAZ headers are inspectable, but no point buffers can be filled.
  if (headerError.ok() && header.compressed()) headerError = io::ReadError::make(io::ReadErrorCode::LazUnsupported);
  if (!headerError.ok()) {
    if (opt.brief) std::printf("%-60s  FAILED %s\n", path.string().c_str(), io::readErrorName(headerError.code));
    else printError(headerError);
    return report;
  }
  report.bytes = header.revision().size;

  io::DecodeOptions options;
  options.maxLoadedPoints = opt.maxPoints;
  options.shuffleBlocks = opt.shuffle;
  options.chunkBytes = opt.chunkBytes;
  options.clock = &clock;
  const io::DecodePlan plan = io::planDecode(header, opt.maxPoints);
  const io::DecodeTarget target = buffers.target(plan);

  io::DecodeResult result;
  for (int i = 0; i < std::max(1, opt.repeat); ++i) {
    io::DecodeResult r = io::decodeCloud(path, header, target, options, nullptr);
    if (i == 0 || r.timings.totalMs < result.timings.totalMs) result = std::move(r);
    if (!result.ok()) break;
  }
  if (!result.ok()) {
    if (opt.brief) std::printf("%-60s  FAILED %s\n", path.string().c_str(), io::readErrorName(result.error.code));
    else printError(result.error);
    return report;
  }

  const CloudStats& s = result.stats;
  report.ok = true;
  report.sourcePoints = s.sourcePointCount;
  report.loadedPoints = s.loadedPointCount;
  report.totalMs = headerMs + result.timings.totalMs;
  report.quantization = s.sourceQuantization;
  report.maxLocal = s.maxLocalMetres;

  if (opt.brief) {
    std::printf("%-60s  %-17s %12s pts  quant %.3g m  local %.1f m  %.2f ms\n", path.string().c_str(),
                formatLabel(header).c_str(), groupDigits(s.sourcePointCount).c_str(), s.sourceQuantization,
                s.maxLocalMetres, report.totalMs);
    return report;
  }

  if (header.las) {
    const io::LasInfo& las = *header.las;
    std::printf("  %-20s %s, point format %u, record %u bytes (%u extra), %s bytes\n", "format",
                formatLabel(header).c_str(), las.pointFormat, las.recordLength,
                las.recordLength - las.standardRecordLength, groupDigits(header.revision().size).c_str());
    std::printf("  %-20s %s / %s, day %u of %u\n", "written by", las.systemIdentifier.c_str(),
                las.generatingSoftware.c_str(), las.creationDay, las.creationYear);
    printVec("scale", las.scale);
    printVec("offset", las.offset);
    std::printf("  %-20s", "fields");
    for (const io::FieldDescription& f : las.fields) {
      if (f.bits > 0) std::printf(" %s:%ub", f.name.c_str(), f.bits);
      else std::printf(" %s:%c%u%s", f.name.c_str(), f.typeChar, f.size, f.count != 1 ? ("x" + std::to_string(f.count)).c_str() : "");
    }
    std::printf("\n");
  } else {
    const io::PcdHeader& pcd = header.layout;
    std::printf("  %-20s %s (VERSION %s), %s bytes\n", "format", formatName(pcd.format),
                pcd.version.empty() ? "-" : pcd.version.c_str(), groupDigits(header.revision().size).c_str());
    std::printf("  %-20s", "fields");
    for (const io::PcdField& f : pcd.fields) {
      std::printf(" %s:%c%u", f.name.c_str(), f.typeChar, f.size);
      if (f.count != 1) std::printf("x%u", f.count);
      if (f.role != io::FieldRole::None && f.role != io::FieldRole::Padding) std::printf("(%s)", roleName(f.role));
    }
    std::printf("\n");
    std::printf("  %-20s %" PRIu64 " x %" PRIu64 "\n", "width x height", pcd.width, pcd.height);
  }
  if (header.crs.source != io::CrsSource::None) {
    const io::CoordinateSystem& crs = header.crs;
    std::printf("  %-20s %s \"%s\" EPSG:%u%s", "coordinate system", crs.source == io::CrsSource::Wkt ? "WKT" : "GeoTIFF",
                crs.name.c_str(), crs.epsg, crs.geographic ? " (geographic)" : "");
    if (crs.verticalEpsg != 0 || !crs.verticalName.empty()) {  // no vertical system given: nothing to show
      std::printf(", vertical \"%s\" EPSG:%u", crs.verticalName.c_str(), crs.verticalEpsg);
    }
    std::printf(", units %s / %s\n", unitLabel(crs.horizontal).c_str(), unitLabel(crs.vertical).c_str());
  }
  std::printf("  %-20s %s source, %s valid, %s loaded", "points", groupDigits(s.sourcePointCount).c_str(),
              groupDigits(s.validPointCount).c_str(), groupDigits(s.loadedPointCount).c_str());
  if (result.plan.subset && s.validPointCount > 0) {
    std::printf(" (subset, %.0f%% of points)",
                100.0 * static_cast<double>(s.loadedPointCount) / static_cast<double>(s.validPointCount));
  }
  std::printf("\n");
  printVec("origin (world)", s.origin);
  printBounds("source bounds", s.sourceBounds);
  printBounds("robust bounds", s.robustBounds);
  std::printf("  %-20s %.6g m%s\n", "source quantization", s.sourceQuantization,
              s.coarseQuantization() ? "  [coarse: > 1 cm]" : "");
  if (header.withheldField >= 0) std::printf("  %-20s %s\n", "withheld points", groupDigits(s.withheldPointCount).c_str());
  std::printf("  %-20s %.3f m", "max local magnitude", s.maxLocalMetres);
  if (header.crs.source != io::CrsSource::None) {
    std::printf(" (x / y %.6g %s, z %.6g %s)", s.maxLocalHorizontal, unitLabel(header.crs.horizontal).c_str(),
                s.maxLocalVertical, unitLabel(header.crs.vertical).c_str());
  }
  std::printf("%s\n", s.largeLocalMagnitude() ? "  [large: > 50 km]" : "");
  if (s.intensityLo && s.intensityHi) {
    std::printf("  %-20s %.4g .. %.4g (2%% / 98%%)\n", "intensity range", *s.intensityLo, *s.intensityHi);
  }
  if (s.principalYaw) std::printf("  %-20s %.2f deg\n", "principal XY dir", radToDeg(*s.principalYaw));
  else std::printf("  %-20s none\n", "principal XY dir");
  std::printf("  %-20s %s bytes (%.3f per point)\n", "index map", groupDigits(result.indexMap.memoryBytes()).c_str(),
              s.loadedPointCount > 0
                  ? static_cast<double>(result.indexMap.memoryBytes()) / static_cast<double>(s.loadedPointCount)
                  : 0.0);
  std::printf("  %-20s %s bytes\n", "estimated peak", groupDigits(io::estimateDecodePeakBytes(header, plan)).c_str());
  for (const io::HeaderWarning& w : header.warnings()) {
    std::printf("  %-20s %s \"%s\"", "warning", io::headerWarningName(w.code), w.token.c_str());
    if (w.line != 0) std::printf(" (line %" PRIu64 ")", w.line);
    std::printf("\n");
  }
  const io::DecodeTimings& t = result.timings;
  std::printf("  %-20s header %.2f · read %.2f · lzf %.2f · decode %.2f · shuffle %.2f · stats %.2f · total %.2f ms\n",
              "timings", headerMs, t.readMs, t.decompressMs, t.decodeMs, t.shuffleMs, t.statsMs, report.totalMs);
  return report;
}

double percentile(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const auto k = static_cast<size_t>(q * static_cast<double>(v.size() - 1) + 0.5);
  return v[std::min(k, v.size() - 1)];
}

std::vector<fs::path> collect(const fs::path& root) {
  std::vector<fs::path> out;
  std::error_code ec;
  if (!fs::is_directory(root, ec)) {
    out.push_back(root);
    return out;
  }
  for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
       it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) break;
    const fs::path& p = it->path();
    if (p.filename().string().starts_with(".")) {
      if (it->is_directory(ec)) it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(ec) && io::hasCloudExtension(p.filename().string())) out.push_back(p);
  }
  std::sort(out.begin(), out.end());
  return out;
}

int runSynthetic(uint64_t count) {
  SyntheticCloudSpec spec;
  spec.pointCount = count;
  std::vector<PackedPosition> positions(count);
  SteadyClock clock;
  const double t0 = clock.nowSeconds();
  const auto stats = generateSyntheticCloud(spec, positions.data(), nullptr);
  const double ms = (clock.nowSeconds() - t0) * 1000.0;
  if (!stats) {
    std::fprintf(stderr, "generation failed\n");
    return 1;
  }
  std::printf("synthetic cloud\n");
  std::printf("  %-20s %s\n", "points", groupDigits(stats->loadedPointCount).c_str());
  printVec("origin (world)", stats->origin);
  printBounds("source bounds", stats->sourceBounds);
  printBounds("robust bounds", stats->robustBounds);
  std::printf("  %-20s %.6g m\n", "source quantization", stats->sourceQuantization);
  std::printf("  %-20s %.3f m\n", "max local magnitude", stats->maxLocalMetres);
  if (stats->principalYaw) std::printf("  %-20s %.2f deg\n", "principal XY dir", radToDeg(*stats->principalYaw));
  else std::printf("  %-20s none\n", "principal XY dir");
  std::printf("  %-20s %.2f ms\n", "generate + stats", ms);
  return 0;
}

/// Opens `folder` in an Engine (8 scan threads, as in the App) and reports
/// when the listing, the headers and the first cloud were done. With
/// `measureNext`, also switches to the second file and reports the load time.
int runScan(const fs::path& folder, bool measureNext) {
  struct Waiter {
    std::mutex mutex;
    std::condition_variable cv;
    uint64_t signals = 0;
    static void callback(void* ctx, EventKind) {
      auto* w = static_cast<Waiter*>(ctx);
      {
        std::lock_guard<std::mutex> lock(w->mutex);
        ++w->signals;
      }
      w->cv.notify_all();
    }
  } waiter;
  HeapAllocator heap;
  SteadyClock clock;
  EngineConfig config;
  config.allocator = &heap;
  config.clock = &clock;
  std::unique_ptr<Engine> engine = makeEngine(config);
  engine->setEventCallback(&Waiter::callback, &waiter);
  engine->setViewport(2880, 1800, 2.0f);

  auto pumpUntil = [&](const auto& done) {
    for (;;) {
      uint64_t seen;
      {
        std::lock_guard<std::mutex> lock(waiter.mutex);
        seen = waiter.signals;
      }
      engine->processPendingEvents();
      if (done()) return;
      std::unique_lock<std::mutex> lock(waiter.mutex);
      waiter.cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return waiter.signals != seen; });
    }
  };

  const double t0 = clock.nowSeconds();
  if (engine->openFolder(folder.string().c_str()) != OpenResult::Opened) {
    std::fprintf(stderr, "cloudinfo: cannot open %s\n", folder.string().c_str());
    return 1;
  }
  double listedAt = 0.0, headersAt = 0.0, shownAt = 0.0;
  pumpUntil([&] {
    const UiSnapshot s = engine->snapshot();
    const double t = clock.nowSeconds();
    if (listedAt == 0.0 && s.hud.selected != 0) listedAt = t;  // the first file is selected once the listing is done
    if (headersAt == 0.0 && !s.scanning) headersAt = t;
    if (shownAt == 0.0 && s.hasData && s.hud.status == LoadStatus::Idle) shownAt = t;
    return headersAt != 0.0 && shownAt != 0.0;
  });
  const UiSnapshot s = engine->snapshot();
  std::printf("scan %s\n", folder.filename().string().c_str());
  std::printf("  %-22s %u\n", "files", s.totalFiles);
  std::printf("  %-22s %.1f ms\n", "listing done", (listedAt - t0) * 1000.0);
  std::printf("  %-22s %.1f ms\n", "all headers read", (headersAt - t0) * 1000.0);
  std::printf("  %-22s %.1f ms (%s points, decode %.1f ms)\n", "first cloud ready", (shownAt - t0) * 1000.0,
              groupDigits(s.hud.loadedPointCount).c_str(), s.perf.lastDecodeMs);
  if (measureNext && s.matchingFiles > 1) {
    engine->perform(Action::Next);
    pumpUntil([&] {
      const UiSnapshot n = engine->snapshot();
      return n.hud.displayed == n.hud.selected && n.hud.status == LoadStatus::Idle;
    });
    const UiSnapshot n = engine->snapshot();
    std::printf("  %-22s %.1f ms (%s points, decode %.1f ms)\n", "next file ready", n.perf.lastLoadMs,
                groupDigits(n.hud.loadedPointCount).c_str(), n.perf.lastDecodeMs);
  }
  engine->setEventCallback(nullptr, nullptr);
  engine->shutdown();
  return 0;
}

int usage() {
  std::fprintf(stderr,
               "usage: cloudinfo [options] <file-or-folder>...\n"
               "       cloudinfo --synthetic [pointCount]\n"
               "       cloudinfo --scan <folder> [--next]\n"
               "options:\n"
               "  --brief           one line per file\n"
               "  --max-points N    load at most N points (whole random blocks)\n"
               "  --no-shuffle      keep the file order (to measure the shuffle)\n"
               "  --chunk-bytes N   read chunk size (default 4 MiB)\n"
               "  --repeat N        decode each file N times and report the fastest\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return usage();
  if (std::strcmp(argv[1], "--synthetic") == 0) {
    const uint64_t count = argc >= 3 ? std::strtoull(argv[2], nullptr, 10) : 100000;
    return runSynthetic(count == 0 ? 1 : count);
  }
  if (std::strcmp(argv[1], "--scan") == 0) {
    if (argc < 3) return usage();
    return runScan(argv[2], argc >= 4 && std::strcmp(argv[3], "--next") == 0);
  }

  Options opt;
  std::vector<fs::path> files;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto value = [&]() -> uint64_t {
      if (i + 1 >= argc) {
        usage();
        std::exit(2);
      }
      return std::strtoull(argv[++i], nullptr, 10);
    };
    if (arg == "--brief") opt.brief = true;
    else if (arg == "--no-shuffle") opt.shuffle = false;
    else if (arg == "--max-points") opt.maxPoints = value();
    else if (arg == "--chunk-bytes") opt.chunkBytes = static_cast<size_t>(std::max<uint64_t>(1, value()));
    else if (arg == "--repeat") opt.repeat = static_cast<int>(std::max<uint64_t>(1, value()));
    else if (arg.starts_with("--")) return usage();
    else {
      const std::vector<fs::path> found = collect(arg);
      files.insert(files.end(), found.begin(), found.end());
    }
  }
  if (files.empty()) {
    std::fprintf(stderr, "cloudinfo: no .pcd files found\n");
    return 1;
  }

  Buffers buffers;
  std::vector<double> times;
  uint64_t okCount = 0, bytes = 0, sourcePoints = 0, loadedPoints = 0, coarse = 0, large = 0;
  double totalMs = 0.0, maxQuant = 0.0, maxLocal = 0.0;
  for (const fs::path& f : files) {
    const FileReport r = inspectFile(f, opt, buffers);
    if (!r.ok) continue;
    ++okCount;
    bytes += r.bytes;
    sourcePoints += r.sourcePoints;
    loadedPoints += r.loadedPoints;
    totalMs += r.totalMs;
    times.push_back(r.totalMs);
    maxQuant = std::max(maxQuant, r.quantization);
    maxLocal = std::max(maxLocal, r.maxLocal);
    CloudStats q;
    q.sourceQuantization = r.quantization;
    if (q.coarseQuantization()) ++coarse;
    if (r.maxLocal > kLargeLocalMagnitudeMetres) ++large;
  }

  if (files.size() > 1) {
    std::printf("summary\n");
    std::printf("  %-20s %zu (%" PRIu64 " ok, %" PRIu64 " failed)\n", "files", files.size(), okCount,
                static_cast<uint64_t>(files.size()) - okCount);
    std::printf("  %-20s %s source, %s loaded\n", "points", groupDigits(sourcePoints).c_str(),
                groupDigits(loadedPoints).c_str());
    std::printf("  %-20s %s (%.1f MB)\n", "bytes", groupDigits(bytes).c_str(), static_cast<double>(bytes) / 1e6);
    std::printf("  %-20s total %.1f ms, per file p50 %.2f ms, p95 %.2f ms, max %.2f ms\n", "time (header+decode)",
                totalMs, percentile(times, 0.5), percentile(times, 0.95), percentile(times, 1.0));
    if (totalMs > 0.0) {
      std::printf("  %-20s %.0f MB/s, %.1f M points/s\n", "throughput", static_cast<double>(bytes) / 1e3 / totalMs,
                  static_cast<double>(sourcePoints) / 1e3 / totalMs);
    }
    std::printf("  %-20s max %.6g m (%" PRIu64 " files > 1 cm)\n", "source quantization", maxQuant, coarse);
    std::printf("  %-20s max %.3f m (%" PRIu64 " files > 50 km)\n", "max local magnitude", maxLocal, large);
  }
  return okCount == files.size() ? 0 : 1;
}
