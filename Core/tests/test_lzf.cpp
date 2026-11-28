// LZF decoder against liblzf (the reference implementation, tests only).

#include <catch_amalgamated.hpp>

#include <cstring>
#include <string>
#include <vector>

#include "data/Random.hpp"
#include "io/Lzf.hpp"
#include "support/PcdTestWriter.hpp"

extern "C" {
#include "lzf.h"
}

using namespace pointloom;
using namespace pointloom::io;

namespace {

std::string randomBytes(size_t n, uint64_t seed, int alphabet) {
  SplitMix64 rng(seed);
  std::string s(n, '\0');
  for (char& c : s) c = static_cast<char>(rng.next() % static_cast<uint64_t>(alphabet));
  return s;
}

/// Point-cloud-like data: slowly varying floats, which LZF compresses well.
std::string floatPlanes(size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    const float v = 1000.0f + 0.25f * static_cast<float>(i % 512);
    char b[4];
    std::memcpy(b, &v, 4);
    s.append(b, 4);
  }
  return s;
}

std::string decode(const std::string& compressed, size_t outLen, LzfStatus& status) {
  std::string out(outLen, '\0');
  const LzfResult r = lzfDecompress(reinterpret_cast<const uint8_t*>(compressed.data()), compressed.size(),
                                    reinterpret_cast<uint8_t*>(out.data()), out.size());
  status = r.status;
  out.resize(r.written);
  return out;
}

}  // namespace

TEST_CASE("LZF round trip matches liblzf on varied data", "[lzf]") {
  const std::vector<std::string> inputs = {
      std::string(1, 'a'),
      std::string(1000, 'z'),                // long overlapping back references
      randomBytes(10000, 1, 256),            // mostly literals
      randomBytes(50000, 2, 4),              // short matches
      floatPlanes(100000),                   // typical PCD planes
      std::string("abcabcabcabcabcabcabcabcabc") + randomBytes(300, 3, 256) + std::string(9000, '\0'),
  };
  for (const std::string& input : inputs) {
    CAPTURE(input.size());
    const std::string compressed = test::lzfCompress(input);
    LzfStatus status;
    const std::string ours = decode(compressed, input.size(), status);
    REQUIRE(status == LzfStatus::Ok);
    CHECK(ours == input);

    std::string reference(input.size(), '\0');
    const unsigned n = lzf_decompress(compressed.data(), static_cast<unsigned>(compressed.size()), reference.data(),
                                      static_cast<unsigned>(reference.size()));
    CHECK(n == input.size());
    CHECK(reference == ours);
  }
}

TEST_CASE("LZF rejects corrupt streams without reading or writing out of bounds", "[lzf]") {
  const std::string input = floatPlanes(4096) + randomBytes(2000, 9, 256);
  const std::string compressed = test::lzfCompress(input);

  SECTION("every truncation either fails or decodes a prefix") {
    for (size_t len = 0; len < compressed.size(); ++len) {
      LzfStatus status;
      const std::string out = decode(compressed.substr(0, len), input.size(), status);
      if (status == LzfStatus::Ok) {
        CHECK(out.size() < input.size());
        CHECK(input.compare(0, out.size(), out) == 0);
      } else {
        CHECK(status == LzfStatus::Corrupt);
      }
    }
  }
  SECTION("an output buffer that is too small") {
    LzfStatus status;
    decode(compressed, input.size() - 1, status);
    CHECK(status == LzfStatus::OutputOverflow);
    decode(compressed, 0, status);
    CHECK(status == LzfStatus::OutputOverflow);
  }
  SECTION("a back reference before the start of the output") {
    // ctrl 0x20: length 1 + 2, distance ((0 << 8) | 0) + 1 = 1, but nothing was written yet.
    const std::string bad("\x20\x00", 2);
    LzfStatus status;
    decode(bad, 100, status);
    CHECK(status == LzfStatus::Corrupt);
    // One literal byte, then a reference 2 bytes back.
    const std::string bad2("\x00" "A" "\x20\x01", 4);
    decode(bad2, 100, status);
    CHECK(status == LzfStatus::Corrupt);
  }
  SECTION("a literal run longer than the input") {
    const std::string bad("\x1f" "abc", 4);  // claims 32 literal bytes
    LzfStatus status;
    decode(bad, 100, status);
    CHECK(status == LzfStatus::Corrupt);
  }
  SECTION("a long back reference without its length byte") {
    const std::string bad("\x00" "A" "\xe0", 3);  // len 7 needs two more bytes
    LzfStatus status;
    decode(bad, 100, status);
    CHECK(status == LzfStatus::Corrupt);
  }
  SECTION("random garbage never crashes") {
    for (uint64_t seed = 0; seed < 300; ++seed) {
      const std::string garbage = randomBytes(1 + seed * 7, seed, 256);
      LzfStatus status;
      decode(garbage, 4096, status);
      CHECK((status == LzfStatus::Ok || status == LzfStatus::Corrupt || status == LzfStatus::OutputOverflow));
    }
  }
  SECTION("flipped bytes never crash") {
    SplitMix64 rng(42);
    for (int trial = 0; trial < 500; ++trial) {
      std::string mutated = compressed;
      mutated[rng.next() % mutated.size()] = static_cast<char>(rng.next());
      LzfStatus status;
      decode(mutated, input.size(), status);
      CHECK((status == LzfStatus::Ok || status == LzfStatus::Corrupt || status == LzfStatus::OutputOverflow));
    }
  }
}

TEST_CASE("LZF decoding can be cancelled", "[lzf]") {
  const std::string input(12u << 20, 'x');
  const std::string compressed = test::lzfCompress(input);
  std::string out(input.size(), '\0');
  std::atomic<bool> cancel{true};
  const LzfResult r = lzfDecompress(reinterpret_cast<const uint8_t*>(compressed.data()), compressed.size(),
                                    reinterpret_cast<uint8_t*>(out.data()), out.size(), &cancel);
  CHECK(r.status == LzfStatus::Cancelled);
  CHECK(r.written < input.size());
}
