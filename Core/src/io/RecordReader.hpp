#pragma once

// Sequential, chunked access to the records of a PCD file (SPEC 8.1, ADR-015).
// All three DATA formats come out as the same thing: batches of records with
// one (base, stride) view per field, so every consumer (display decoder,
// Dataset re-reads) shares one parsing path.
//   binary:            chunks of whole interleaved records, read with pread.
//   binary_compressed: the LZF block is read in chunks, decompressed once,
//                      then served from the per-field planes.
//   ascii:             lines are parsed (fast_float) into interleaved records
//                      laid out like the binary format.
// The file revision is checked when opening and at the end; any read failure
// on a file that changed meanwhile is reported as Stale.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

#include "io/FileAccess.hpp"
#include "io/PcdHeader.hpp"
#include "pointloom/Clock.hpp"

namespace pointloom::io {

inline constexpr size_t kDefaultChunkBytes = size_t{4} << 20;
/// An ASCII line longer than this is treated as corrupt data.
inline constexpr size_t kMaxAsciiLineBytes = size_t{16} << 20;

struct FieldView {
  const uint8_t* base = nullptr;  // element 0 of the batch's first record
  size_t stride = 0;              // bytes from one record to the next
};

struct RecordBatch {
  uint64_t first = 0;  // index of the first record (file order)
  size_t count = 0;
  std::vector<FieldView> fields;  // one per header field; padding fields stay empty

  /// Element 0 of field `field` in record `first + k`.
  const uint8_t* at(int field, size_t k) const noexcept {
    const FieldView& v = fields[static_cast<size_t>(field)];
    return v.base + k * v.stride;
  }
};

struct ReadControl {
  size_t chunkBytes = kDefaultChunkBytes;
  const std::atomic<bool>* cancel = nullptr;
  /// Times file reads and LZF decompression (nullptr: not timed).
  const Clock* clock = nullptr;
  /// Called after each chunk has been read from the file (tests use it to
  /// rewrite the file or cancel mid-way).
  std::function<void(uint64_t chunkIndex)> afterChunk;
  /// binary_compressed keeps the compressed block and the decompressed data in
  /// memory; refuse (TooLarge) when together they exceed this.
  uint64_t maxTemporaryBytes = std::numeric_limits<uint64_t>::max();
};

class RecordReader {
 public:
  /// `header` must outlive the reader. Only fields with `neededFields[i]` set
  /// are parsed in ASCII files; binary views cover every non-padding field.
  RecordReader(const PcdHeader& header, std::vector<bool> neededFields, ReadControl control);
  ~RecordReader();
  RecordReader(const RecordReader&) = delete;
  RecordReader& operator=(const RecordReader&) = delete;

  /// Checks the revision against the header (Stale if the file changed) and opens the file.
  ReadError open(const std::filesystem::path& path);

  /// Next batch in file order. Returns false at the end of the data or on an
  /// error (see error()). Polls the cancel flag before every chunk.
  bool next(RecordBatch& batch);
  const ReadError& error() const noexcept { return error_; }

  /// Call after the last batch: Stale if the file changed while reading.
  ReadError finish();

  double ioSeconds() const noexcept { return ioSeconds_; }
  double decompressSeconds() const noexcept { return decompressSeconds_; }
  uint64_t bytesRead() const noexcept { return bytesRead_; }

 private:
  struct TokenSlot {
    uint32_t field = 0;
    uint32_t element = 0;
  };

  bool nextBinary(RecordBatch& batch);
  bool nextCompressed(RecordBatch& batch);
  bool nextAscii(RecordBatch& batch);
  bool loadCompressed();
  /// 1: a line, 0: end of file, -1: error.
  int nextLine(std::string_view& line);
  /// 1: parsed, 0: blank line, -1: error.
  int parseAsciiLine(std::string_view line, uint8_t* record);

  size_t readFile(uint64_t offset, void* dst, size_t bytes, ReadError& error);
  void chunkDone();
  bool cancelled() const noexcept;
  double now() const noexcept;
  bool fail(ReadError error);
  void ensureRecordBuffer(size_t bytes, bool zeroed);
  void interleavedViews(RecordBatch& batch, const uint8_t* records) const;

  const PcdHeader& header_;
  std::vector<bool> needed_;
  ReadControl control_;
  std::filesystem::path path_;
  ReadOnlyFile file_;
  ReadError error_;
  bool failed_ = false;
  uint64_t nextRecord_ = 0;
  uint64_t chunkIndex_ = 0;
  double ioSeconds_ = 0.0;
  double decompressSeconds_ = 0.0;
  uint64_t bytesRead_ = 0;

  // Interleaved records (binary chunks, parsed ASCII records).
  std::unique_ptr<uint8_t[]> records_;
  size_t recordsBytes_ = 0;

  // binary_compressed planes.
  std::unique_ptr<uint8_t[]> planes_;
  bool planesReady_ = false;

  // ASCII text window: [textPos_, textEnd_) is unconsumed; '\n' was searched up to textScan_.
  std::unique_ptr<char[]> text_;
  size_t textCapacity_ = 0;
  size_t textPos_ = 0;
  size_t textEnd_ = 0;
  size_t textScan_ = 0;
  uint64_t textFileOffset_ = 0;
  bool textEof_ = false;
  uint64_t lineNo_ = 0;
  std::vector<std::string_view> tokens_;
  std::vector<TokenSlot> slotsWithPadding_;
  std::vector<TokenSlot> slotsWithoutPadding_;
  std::vector<uint8_t> packedColor_;  // per field: F4 "rgb"/"rgba" that may be written as an integer
};

}  // namespace pointloom::io
