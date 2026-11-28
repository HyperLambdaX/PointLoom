#include "workspace/NaturalSort.hpp"

#include <cstddef>

namespace pointloom::workspace {
namespace {

bool isDigit(unsigned char c) noexcept { return c >= '0' && c <= '9'; }

unsigned char fold(unsigned char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c - 'A' + 'a') : c; }

}  // namespace

int naturalCompare(std::string_view a, std::string_view b) noexcept {
  size_t i = 0, j = 0;
  int zerosTieBreak = 0;  // fewer leading zeros first, used only if all else is equal
  while (i < a.size() && j < b.size()) {
    const auto ca = static_cast<unsigned char>(a[i]);
    const auto cb = static_cast<unsigned char>(b[j]);
    if (isDigit(ca) && isDigit(cb)) {
      // Skip leading zeros, then the longer run is the larger number.
      size_t za = i, zb = j;
      while (za < a.size() && a[za] == '0') ++za;
      while (zb < b.size() && b[zb] == '0') ++zb;
      size_t ea = za, eb = zb;
      while (ea < a.size() && isDigit(static_cast<unsigned char>(a[ea]))) ++ea;
      while (eb < b.size() && isDigit(static_cast<unsigned char>(b[eb]))) ++eb;
      const size_t la = ea - za, lb = eb - zb;
      if (la != lb) return la < lb ? -1 : 1;
      for (size_t k = 0; k < la; ++k) {
        if (a[za + k] != b[zb + k]) return static_cast<unsigned char>(a[za + k]) < static_cast<unsigned char>(b[zb + k]) ? -1 : 1;
      }
      if (zerosTieBreak == 0 && (za - i) != (zb - j)) zerosTieBreak = (za - i) < (zb - j) ? -1 : 1;
      i = ea;
      j = eb;
      continue;
    }
    const unsigned char fa = fold(ca), fb = fold(cb);
    if (fa != fb) return fa < fb ? -1 : 1;
    ++i;
    ++j;
  }
  if (i < a.size()) return 1;   // b is a prefix of a
  if (j < b.size()) return -1;  // a is a prefix of b
  if (zerosTieBreak != 0) return zerosTieBreak;
  // Equal ignoring case: keep the order total with plain bytes.
  if (a == b) return 0;
  return a < b ? -1 : 1;
}

}  // namespace pointloom::workspace
