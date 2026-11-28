#include "io/Lzf.hpp"

#include <cstring>

namespace pointloom::io {
namespace {

// Most chunks are 2-4 bytes long. Short copies go byte by byte: wide stores
// followed by loads of the bytes just written (the next back reference) stall
// store-to-load forwarding. Longer back references are copied in fixed-size
// pieces when the output has room for the overrun; bytes written past the
// end of a piece are overwritten by the following chunks.
constexpr size_t kShortCopy = 8;

}  // namespace

LzfResult lzfDecompress(const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen,
                        const std::atomic<bool>* cancel) noexcept {
  constexpr size_t kCancelPollBytes = size_t{4} << 20;
  size_t ip = 0;
  size_t op = 0;
  size_t nextPoll = kCancelPollBytes;

  auto fail = [&](LzfStatus status, size_t at) {
    LzfResult r;
    r.status = status;
    r.written = op;
    r.inputOffset = at;
    return r;
  };

  while (ip < inLen) {
    if (op >= nextPoll) {
      if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) return fail(LzfStatus::Cancelled, ip);
      nextPoll = op + kCancelPollBytes;
    }
    const size_t chunkStart = ip;
    const unsigned ctrl = in[ip++];
    if (ctrl < 32) {  // literal run of ctrl + 1 bytes
      const size_t run = ctrl + 1u;
      if (run > inLen - ip) return fail(LzfStatus::Corrupt, chunkStart);
      if (run > outLen - op) return fail(LzfStatus::OutputOverflow, chunkStart);
      if (run <= kShortCopy) {
        for (size_t k = 0; k < run; ++k) out[op + k] = in[ip + k];
      } else {
        std::memcpy(out + op, in + ip, run);
      }
      ip += run;
      op += run;
      continue;
    }

    // Back reference: len + 2 bytes from `distance` bytes back.
    size_t len = ctrl >> 5;
    const size_t need = len == 7 ? 2 : 1;
    if (need > inLen - ip) return fail(LzfStatus::Corrupt, chunkStart);
    if (len == 7) len += in[ip++];
    const size_t distance = ((static_cast<size_t>(ctrl) & 31u) << 8) + in[ip++] + 1u;
    len += 2;
    if (distance > op) return fail(LzfStatus::Corrupt, chunkStart);
    if (len > outLen - op) return fail(LzfStatus::OutputOverflow, chunkStart);

    uint8_t* dst = out + op;
    const uint8_t* src = dst - distance;
    if (len <= kShortCopy) {
      for (size_t k = 0; k < len; ++k) dst[k] = src[k];  // may overlap: byte order matters
    } else if (distance >= 16 && outLen - op >= len + 16) {
      // Each 16-byte piece reads only bytes that are already final.
      for (size_t k = 0; k < len; k += 16) std::memcpy(dst + k, src + k, 16);
    } else if (distance >= 8 && outLen - op >= len + 8) {
      for (size_t k = 0; k < len; k += 8) std::memcpy(dst + k, src + k, 8);
    } else if (distance == 1) {
      std::memset(dst, *src, len);
    } else {
      for (size_t k = 0; k < len; ++k) dst[k] = src[k];  // overlapping repeat
    }
    op += len;
  }

  LzfResult r;
  r.written = op;
  r.inputOffset = ip;
  return r;
}

}  // namespace pointloom::io
