// Robustness (SPEC 8.1 robustness, SPEC 10): damaged, truncated, lying or
// rewritten files only ever produce an error or a stale result; cancellation
// returns quickly. The whole suite also runs under AddressSanitizer.

#include <catch_amalgamated.hpp>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "data/Random.hpp"
#include "io/CloudDecoder.hpp"
#include "support/PcdTestWriter.hpp"
#include "support/ReferenceCloud.hpp"

using namespace pointloom;
using namespace pointloom::io;
using namespace pointloom::test;

namespace {

const PcdDataFormat kFormats[] = {PcdDataFormat::Ascii, PcdDataFormat::Binary, PcdDataFormat::BinaryCompressed};

PcdSpec richSpec(PcdDataFormat format, uint64_t points) {
  PcdSpec spec;
  spec.format = format;
  spec.width = points;
  spec.fields = {{"x", 'F', 4, 1},  {"y", 'F', 4, 1},         {"z", 'F', 4, 1},      {"_", 'U', 1, 4},
                 {"rgb", 'F', 4, 1}, {"normal", 'F', 4, 3}, {"intensity", 'U', 2, 1}, {"label", 'U', 4, 1}};
  return spec;
}

/// Decodes after reading the header; the header error if that fails.
DecodeResult tryDecode(const std::filesystem::path& path, DecodeOptions options = {},
                       const std::atomic<bool>* cancel = nullptr) {
  CloudHeader header;
  DecodeResult r;
  r.error = readCloudHeader(path, header);
  if (!r.error.ok()) return r;
  DisplayBuffers buffers;
  const DecodeTarget target = buffers.target(planDecode(header, options.maxLoadedPoints));
  return decodeCloud(path, header, target, options, cancel);
}

bool isError(const DecodeResult& r) {
  return r.error.code != ReadErrorCode::None && r.error.code != ReadErrorCode::Internal &&
         r.error.code != ReadErrorCode::OutOfMemory;
}

}  // namespace

TEST_CASE("Truncated files return an error", "[pcd][robustness]") {
  TempDir dir;
  ReferenceCloud ref;
  ref.invalidPoints = true;
  for (PcdDataFormat format : kFormats) {
    const PcdSpec spec = richSpec(format, 2000);
    const std::string full = buildPcd(spec, ref.valueFn(spec));
    const auto path = dir.file("cut.pcd");
    // A cut inside the last ASCII line can leave a shorter but valid number,
    // so ASCII cuts stop before the last line; binary cuts can go anywhere.
    size_t limit = full.size();
    if (format == PcdDataFormat::Ascii) limit = full.rfind('\n', full.size() - 2) + 1;

    SplitMix64 rng(1234 + static_cast<uint64_t>(format));
    for (int trial = 0; trial < 60; ++trial) {
      const size_t cut = trial == 0 ? 0 : static_cast<size_t>(rng.next() % limit);
      CAPTURE(static_cast<int>(format), cut);
      writeBytes(path, full.substr(0, cut));
      for (size_t chunk : {size_t{64}, kDefaultChunkBytes}) {
        DecodeOptions options;
        options.chunkBytes = chunk;
        const DecodeResult r = tryDecode(path, options);
        CHECK(isError(r));
        CHECK(r.error.code != ReadErrorCode::Stale);
      }
    }
  }
}

TEST_CASE("Mutated headers never crash and never read out of bounds", "[pcd][robustness]") {
  TempDir dir;
  ReferenceCloud ref;
  const auto path = dir.file("mutated.pcd");
  const char* replacements[] = {"0", "1", "4294967295", "18446744073709551615", "99999999999999999999", "-1",
                                "nan", "", "F", "U", "8", "x", "_", "binary", "ascii", "binary_compressed", "#"};
  for (PcdDataFormat format : kFormats) {
    const PcdSpec spec = richSpec(format, 500);
    const std::string full = buildPcd(spec, ref.valueFn(spec));
    const size_t headerEnd = full.find("DATA ") + 1;
    SplitMix64 rng(99 + static_cast<uint64_t>(format));
    for (int trial = 0; trial < 400; ++trial) {
      std::string mutated = full;
      const size_t at = static_cast<size_t>(rng.next() % headerEnd);
      switch (rng.next() % 4) {
        case 0: {  // replace the token at `at`
          size_t b = mutated.find_last_of(" \n", at);
          b = b == std::string::npos ? 0 : b + 1;
          const size_t e = mutated.find_first_of(" \n", at);
          mutated.replace(b, e - b, replacements[rng.next() % std::size(replacements)]);
          break;
        }
        case 1: mutated[at] = static_cast<char>(rng.next()); break;  // flip a byte
        case 2: {  // delete a line
          const size_t b = mutated.rfind('\n', at);
          const size_t e = mutated.find('\n', at);
          if (b != std::string::npos && e != std::string::npos) mutated.erase(b, e - b);
          break;
        }
        default: {  // duplicate a line
          const size_t b = mutated.rfind('\n', at);
          const size_t e = mutated.find('\n', at);
          if (b != std::string::npos && e != std::string::npos) mutated.insert(b, mutated.substr(b, e - b));
          break;
        }
      }
      writeBytes(path, mutated);
      const DecodeResult r = tryDecode(path);
      // Either a clean result or a structured error; ASan checks the rest.
      CHECK(r.error.code != ReadErrorCode::Internal);
      CHECK(r.error.code != ReadErrorCode::Stale);
      if (r.ok()) CHECK(r.stats.loadedPointCount <= r.stats.sourcePointCount);
    }
  }
}

TEST_CASE("Lying binary_compressed sizes and corrupt LZF payloads", "[pcd][robustness]") {
  TempDir dir;
  ReferenceCloud ref;
  const PcdSpec spec = richSpec(PcdDataFormat::BinaryCompressed, 1500);
  const std::string full = buildPcd(spec, ref.valueFn(spec));
  const size_t data = full.find("DATA binary_compressed\n") + std::string("DATA binary_compressed\n").size();
  const auto path = dir.file("lzf.pcd");
  auto withSizes = [&](uint32_t compressed, uint32_t uncompressed) {
    std::string f = full;
    std::memcpy(f.data() + data, &compressed, 4);
    std::memcpy(f.data() + data + 4, &uncompressed, 4);
    return f;
  };
  uint32_t compressed = 0, uncompressed = 0;
  std::memcpy(&compressed, full.data() + data, 4);
  std::memcpy(&uncompressed, full.data() + data + 4, 4);

  writeBytes(path, withSizes(compressed, uncompressed + 1));
  CHECK(tryDecode(path).error.code == ReadErrorCode::CorruptData);
  writeBytes(path, withSizes(compressed + 1, uncompressed));
  CHECK(tryDecode(path).error.code == ReadErrorCode::Truncated);
  writeBytes(path, withSizes(compressed - 1, uncompressed));  // stream cut short
  CHECK(tryDecode(path).error.code == ReadErrorCode::CorruptData);
  writeBytes(path, withSizes(0xFFFFFFF0u, 0xFFFFFFF0u));
  CHECK(isError(tryDecode(path)));

  // A budget for the compressed + decompressed buffers.
  writeBytes(path, full);
  DecodeOptions tight;
  tight.maxTemporaryBytes = uncompressed;
  CHECK(tryDecode(path, tight).error.code == ReadErrorCode::TooLarge);
  CHECK(tryDecode(path).ok());

  SplitMix64 rng(7);
  for (int trial = 0; trial < 300; ++trial) {
    std::string mutated = full;
    mutated[data + 8 + rng.next() % compressed] = static_cast<char>(rng.next());
    writeBytes(path, mutated);
    const DecodeResult r = tryDecode(path);
    CHECK((r.ok() || r.error.code == ReadErrorCode::CorruptData));
  }
}

TEST_CASE("A file rewritten while it is read is reported as stale", "[pcd][robustness]") {
  TempDir dir;
  ReferenceCloud ref;
  for (PcdDataFormat format : kFormats) {
    CAPTURE(static_cast<int>(format));
    const PcdSpec spec = richSpec(format, 3000);
    const std::string original = buildPcd(spec, ref.valueFn(spec));
    const auto path = dir.file("rewrite.pcd");

    {  // rewritten between the header and the decode
      writeBytes(path, original);
      CloudHeader header;
      REQUIRE(readCloudHeader(path, header).ok());
      writeBytes(path, original);  // same bytes, new modification time
      bumpModificationTime(path);
      DisplayBuffers buffers;
      const DecodeResult r = decodeCloud(path, header, buffers.target(planDecode(header)), {}, nullptr);
      CHECK(r.stale());
    }
    {  // deleted between the header and the decode
      writeBytes(path, original);
      CloudHeader header;
      REQUIRE(readCloudHeader(path, header).ok());
      std::filesystem::remove(path);
      DisplayBuffers buffers;
      CHECK(decodeCloud(path, header, buffers.target(planDecode(header)), {}, nullptr).stale());
    }
    for (int rewrite = 0; rewrite < 3; ++rewrite) {
      CAPTURE(rewrite);
      writeBytes(path, original);
      DecodeOptions options;
      options.chunkBytes = 512;  // the regular test data compresses to a few KB
      options.afterChunk = [&](uint64_t chunk) {
        if (chunk != 1) return;
        // Simulates an algorithm writing its output over the file.
        if (rewrite == 0) writeBytes(path, original.substr(0, original.size() / 2));        // shorter
        else if (rewrite == 1) writeBytes(path, original + std::string(5000, '7'));         // longer
        else writeBytes(path, std::string(original.size(), 'z'));                           // same size, garbage
        bumpModificationTime(path);
      };
      const DecodeResult r = tryDecode(path, options);
      CHECK(r.stale());
    }
  }
}

TEST_CASE("Cancelling stops within one more chunk and leaks nothing", "[pcd][robustness]") {
  TempDir dir;
  ReferenceCloud ref;
  for (PcdDataFormat format : kFormats) {
    CAPTURE(static_cast<int>(format));
    const PcdSpec spec = richSpec(format, 20000);
    const auto path = dir.file("cancel.pcd");
    writePcd(path, spec, ref.valueFn(spec));

    std::atomic<bool> cancel{false};
    uint64_t lastChunk = 0;
    DecodeOptions options;
    options.chunkBytes = 512;
    options.afterChunk = [&](uint64_t chunk) {
      lastChunk = chunk;
      if (chunk == 2) cancel.store(true);
    };
    const DecodeResult r = tryDecode(path, options, &cancel);
    CHECK(r.cancelled());
    CHECK(lastChunk <= 2);  // no chunk was read after the request

    std::atomic<bool> early{true};
    CHECK(tryDecode(path, {}, &early).cancelled());
  }
}
