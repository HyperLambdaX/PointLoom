#pragma once

// LZF decompression (the liblzf format used by PCD binary_compressed),
// implemented from the format description with full bounds checks (ADR-007).
// liblzf itself is only used by the tests, as the reference compressor.
//
// Stream format: a sequence of chunks, each starting with a control byte c.
//   c < 32:  literal run of c + 1 bytes copied from the input.
//   c >= 32: back reference. len = c >> 5; if len == 7 the next byte is added.
//            distance = ((c & 31) << 8) + next byte + 1, counted back from the
//            current output position. len + 2 bytes are copied; the source
//            may overlap the destination (run-length style repeats).

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace pointloom::io {

enum class LzfStatus : uint8_t {
  Ok,
  Corrupt,         // truncated chunk or a reference before the start of the output
  OutputOverflow,  // the stream decodes to more bytes than the output holds
  Cancelled,
};

struct LzfResult {
  LzfStatus status = LzfStatus::Ok;
  size_t written = 0;      // bytes written to the output
  size_t inputOffset = 0;  // where decoding stopped in the input (error position)
};

/// Decodes `in` into `out`. Never reads or writes outside the given ranges.
/// Polls `cancel` (may be nullptr) every few MB of output.
LzfResult lzfDecompress(const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen,
                        const std::atomic<bool>* cancel = nullptr) noexcept;

}  // namespace pointloom::io
