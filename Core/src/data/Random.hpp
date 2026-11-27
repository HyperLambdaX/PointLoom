#pragma once

#include <cstdint>

namespace pointloom {

/// Small deterministic PRNG (SplitMix64). Unlike <random> distributions, the
/// output is identical on every standard library, which keeps generated data
/// and sampled statistics reproducible.
class SplitMix64 {
 public:
  explicit SplitMix64(uint64_t seed) noexcept : state_(seed) {}

  uint64_t next() noexcept {
    uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }

  /// Uniform in [0, 1).
  double nextDouble() noexcept { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }

  /// Uniform in [lo, hi).
  double uniform(double lo, double hi) noexcept { return lo + (hi - lo) * nextDouble(); }

  /// Stateless hash of a value; handy for "random but indexable" generators.
  static uint64_t hash(uint64_t value) noexcept {
    SplitMix64 r(value);
    return r.next();
  }

 private:
  uint64_t state_;
};

}  // namespace pointloom
