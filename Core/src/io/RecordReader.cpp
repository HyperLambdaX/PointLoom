#include "io/RecordReader.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

#include "fast_float/fast_float.h"
#include "io/Lzf.hpp"

namespace pointloom::io {
namespace {

bool isBlank(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char ca = a[i], cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool allDigits(std::string_view s) noexcept {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

template <typename T>
bool parseFloatToken(std::string_view tok, T& out) noexcept {
  const auto r = fast_float::from_chars(tok.data(), tok.data() + tok.size(), out);
  return r.ec == std::errc() && r.ptr == tok.data() + tok.size();
}

/// Integer token for a field of type `t`. Like PCL, a value written as a
/// float (for example "3.0") is accepted when it fits the type.
bool parseIntegerToken(std::string_view tok, ScalarType t, uint8_t* dst) noexcept {
  std::string_view digits = tok;
  if (!digits.empty() && digits[0] == '+') digits.remove_prefix(1);
  const char* end = digits.data() + digits.size();

  auto store = [&](auto value) {
    std::memcpy(dst, &value, sizeof(value));
    return true;
  };
  auto fits = [](double v, double lo, double hi) { return std::isfinite(v) && v >= lo && v <= hi; };

  if (isSignedInteger(t)) {
    int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(digits.data(), end, v);
    bool ok = ec == std::errc() && ptr == end && !digits.empty();
    if (!ok) {
      double d = 0.0;
      if (!parseFloatToken(tok, d)) return false;
      if (!fits(d, -9.2e18, 9.2e18)) return false;
      v = static_cast<int64_t>(d);
    }
    switch (t) {
      case ScalarType::Int8:
        if (v < std::numeric_limits<int8_t>::min() || v > std::numeric_limits<int8_t>::max()) return false;
        return store(static_cast<int8_t>(v));
      case ScalarType::Int16:
        if (v < std::numeric_limits<int16_t>::min() || v > std::numeric_limits<int16_t>::max()) return false;
        return store(static_cast<int16_t>(v));
      case ScalarType::Int32:
        if (v < std::numeric_limits<int32_t>::min() || v > std::numeric_limits<int32_t>::max()) return false;
        return store(static_cast<int32_t>(v));
      default: return store(v);
    }
  }

  uint64_t v = 0;
  const auto [ptr, ec] = std::from_chars(digits.data(), end, v);
  bool ok = ec == std::errc() && ptr == end && !digits.empty();
  if (!ok) {
    double d = 0.0;
    if (!parseFloatToken(tok, d)) return false;
    if (!fits(d, 0.0, 1.8e19)) return false;
    v = static_cast<uint64_t>(d);
  }
  switch (t) {
    case ScalarType::UInt8:
      if (v > std::numeric_limits<uint8_t>::max()) return false;
      return store(static_cast<uint8_t>(v));
    case ScalarType::UInt16:
      if (v > std::numeric_limits<uint16_t>::max()) return false;
      return store(static_cast<uint16_t>(v));
    case ScalarType::UInt32:
      if (v > std::numeric_limits<uint32_t>::max()) return false;
      return store(static_cast<uint32_t>(v));
    default: return store(v);
  }
}

bool parseAsciiValue(std::string_view tok, ScalarType type, bool packedColor, uint8_t* dst) noexcept {
  switch (type) {
    case ScalarType::Float32: {
      // PCL writes the float "rgb" field as its uint32 bit pattern ("4278190335");
      // older writers printed the float. Digits only = bit pattern.
      if (packedColor && allDigits(tok)) {
        uint64_t bits = 0;
        const auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), bits);
        if (ec != std::errc() || ptr != tok.data() + tok.size() || bits > 0xFFFFFFFFull) return false;
        const auto b32 = static_cast<uint32_t>(bits);
        std::memcpy(dst, &b32, 4);
        return true;
      }
      float v = 0.0f;
      if (!parseFloatToken(tok, v)) return false;
      std::memcpy(dst, &v, 4);
      return true;
    }
    case ScalarType::Float64: {
      double v = 0.0;
      if (!parseFloatToken(tok, v)) return false;
      std::memcpy(dst, &v, 8);
      return true;
    }
    default: return parseIntegerToken(tok, type, dst);
  }
}

}  // namespace

RecordReader::RecordReader(const PcdHeader& header, std::vector<bool> neededFields, ReadControl control)
    : header_(header), needed_(std::move(neededFields)), control_(std::move(control)) {
  needed_.resize(header_.fields.size(), false);
  if (control_.chunkBytes == 0) control_.chunkBytes = 1;
  if (header_.format == PcdDataFormat::Ascii) {
    packedColor_.resize(header_.fields.size(), 0);
    for (size_t f = 0; f < header_.fields.size(); ++f) {
      const PcdField& field = header_.fields[f];
      for (uint32_t e = 0; e < field.count; ++e) {
        slotsWithPadding_.push_back({static_cast<uint32_t>(f), e});
        if (!field.isPadding()) slotsWithoutPadding_.push_back({static_cast<uint32_t>(f), e});
      }
      packedColor_[f] = field.type == ScalarType::Float32 &&
                                (equalsIgnoreCase(field.name, "rgb") || equalsIgnoreCase(field.name, "rgba"))
                            ? 1
                            : 0;
    }
    tokens_.reserve(slotsWithPadding_.size() + 1);
  }
}

RecordReader::~RecordReader() = default;

double RecordReader::now() const noexcept { return control_.clock != nullptr ? control_.clock->nowSeconds() : 0.0; }

bool RecordReader::cancelled() const noexcept {
  return control_.cancel != nullptr && control_.cancel->load(std::memory_order_relaxed);
}

bool RecordReader::fail(ReadError error) {
  // A short read or garbage in a file that changed meanwhile is a stale
  // result, not a broken file.
  if (error.code == ReadErrorCode::Truncated || error.code == ReadErrorCode::CorruptData ||
      error.code == ReadErrorCode::IoError || error.code == ReadErrorCode::NotFound) {
    ReadError statError;
    const FileRevision now = statRevision(path_, statError);
    if (!statError.ok() || !(now == header_.revision)) error.code = ReadErrorCode::Stale;
  }
  error_ = std::move(error);
  failed_ = true;
  return false;
}

ReadError RecordReader::open(const std::filesystem::path& path) {
  path_ = path;
  ReadError statError;
  const FileRevision rev = statRevision(path, statError);
  if (statError.code == ReadErrorCode::NotFound) return ReadError::make(ReadErrorCode::Stale);
  if (!statError.ok()) return statError;
  if (!(rev == header_.revision)) return ReadError::make(ReadErrorCode::Stale);
  ReadError openError = file_.open(path);
  if (openError.code == ReadErrorCode::NotFound) return ReadError::make(ReadErrorCode::Stale);
  if (!openError.ok()) return openError;
  textFileOffset_ = header_.dataOffset;
  lineNo_ = header_.headerLines;
  return {};
}

size_t RecordReader::readFile(uint64_t offset, void* dst, size_t bytes, ReadError& error) {
  const double t0 = now();
  const size_t got = file_.readAt(offset, dst, bytes, error);
  ioSeconds_ += now() - t0;
  bytesRead_ += got;
  return got;
}

void RecordReader::chunkDone() {
  if (control_.afterChunk) control_.afterChunk(chunkIndex_);
  ++chunkIndex_;
}

void RecordReader::ensureRecordBuffer(size_t bytes, bool zeroed) {
  if (recordsBytes_ >= bytes && records_) return;
  records_ = zeroed ? std::unique_ptr<uint8_t[]>(new uint8_t[bytes]()) : std::make_unique_for_overwrite<uint8_t[]>(bytes);
  recordsBytes_ = bytes;
}

void RecordReader::interleavedViews(RecordBatch& batch, const uint8_t* records) const {
  batch.fields.assign(header_.fields.size(), FieldView{});
  for (size_t f = 0; f < header_.fields.size(); ++f) {
    const PcdField& field = header_.fields[f];
    if (field.isPadding()) continue;
    batch.fields[f] = FieldView{records + field.recordOffset, static_cast<size_t>(header_.recordBytes)};
  }
}

bool RecordReader::next(RecordBatch& batch) {
  if (failed_) return false;
  if (nextRecord_ >= header_.pointCount) return false;
  if (cancelled()) return fail(ReadError::make(ReadErrorCode::Cancelled));
  switch (header_.format) {
    case PcdDataFormat::Binary: return nextBinary(batch);
    case PcdDataFormat::BinaryCompressed: return nextCompressed(batch);
    case PcdDataFormat::Ascii: return nextAscii(batch);
  }
  return false;
}

ReadError RecordReader::finish() {
  if (failed_) return error_;
  ReadError statError;
  const FileRevision rev = statRevision(path_, statError);
  if (!statError.ok() || !(rev == header_.revision)) return ReadError::make(ReadErrorCode::Stale);
  return {};
}

// ---- binary -------------------------------------------------------------------

bool RecordReader::nextBinary(RecordBatch& batch) {
  const uint64_t recordBytes = header_.recordBytes;
  const uint64_t perChunk = std::max<uint64_t>(1, control_.chunkBytes / recordBytes);
  const uint64_t count = std::min(perChunk, header_.pointCount - nextRecord_);
  const auto bytes = static_cast<size_t>(count * recordBytes);
  ensureRecordBuffer(bytes, false);

  const uint64_t offset = header_.dataOffset + nextRecord_ * recordBytes;
  ReadError error;
  const size_t got = readFile(offset, records_.get(), bytes, error);
  if (!error.ok()) return fail(std::move(error));
  if (got < bytes) {
    ReadError t = ReadError::make(ReadErrorCode::Truncated);
    t.offset = offset + got;
    return fail(std::move(t));
  }
  chunkDone();

  interleavedViews(batch, records_.get());
  batch.first = nextRecord_;
  batch.count = static_cast<size_t>(count);
  nextRecord_ += count;
  return true;
}

// ---- binary_compressed ---------------------------------------------------------

bool RecordReader::loadCompressed() {
  const uint64_t compressedBytes = header_.compressedBytes;
  const uint64_t uncompressedBytes = header_.uncompressedBytes;
  if (compressedBytes + uncompressedBytes > control_.maxTemporaryBytes) {
    return fail(ReadError::make(ReadErrorCode::TooLarge, "binary_compressed"));
  }

  // The size words must still be what the header saw.
  uint8_t sizes[8];
  ReadError error;
  if (readFile(header_.dataOffset, sizes, sizeof(sizes), error) < sizeof(sizes)) {
    if (!error.ok()) return fail(std::move(error));
    ReadError t = ReadError::make(ReadErrorCode::Truncated);
    t.offset = header_.dataOffset;
    return fail(std::move(t));
  }
  uint32_t storedCompressed = 0, storedUncompressed = 0;
  std::memcpy(&storedCompressed, sizes, 4);
  std::memcpy(&storedUncompressed, sizes + 4, 4);
  if (storedCompressed != compressedBytes || storedUncompressed != uncompressedBytes) {
    ReadError c = ReadError::make(ReadErrorCode::CorruptData, "compressed size");
    c.offset = header_.dataOffset;
    return fail(std::move(c));
  }

  auto compressed = std::make_unique_for_overwrite<uint8_t[]>(static_cast<size_t>(compressedBytes));
  const uint64_t base = header_.dataOffset + 8;
  for (uint64_t done = 0; done < compressedBytes;) {
    if (cancelled()) return fail(ReadError::make(ReadErrorCode::Cancelled));
    const auto want = static_cast<size_t>(std::min<uint64_t>(control_.chunkBytes, compressedBytes - done));
    const size_t got = readFile(base + done, compressed.get() + done, want, error);
    if (!error.ok()) return fail(std::move(error));
    if (got < want) {
      ReadError t = ReadError::make(ReadErrorCode::Truncated);
      t.offset = base + done + got;
      return fail(std::move(t));
    }
    done += want;
    chunkDone();
  }
  if (cancelled()) return fail(ReadError::make(ReadErrorCode::Cancelled));

  planes_ = std::make_unique_for_overwrite<uint8_t[]>(static_cast<size_t>(std::max<uint64_t>(uncompressedBytes, 1)));
  const double t0 = now();
  const LzfResult r = lzfDecompress(compressed.get(), static_cast<size_t>(compressedBytes), planes_.get(),
                                    static_cast<size_t>(uncompressedBytes), control_.cancel);
  decompressSeconds_ += now() - t0;
  compressed.reset();
  if (r.status == LzfStatus::Cancelled) return fail(ReadError::make(ReadErrorCode::Cancelled));
  if (r.status != LzfStatus::Ok || r.written != uncompressedBytes) {
    ReadError c = ReadError::make(ReadErrorCode::CorruptData, "lzf");
    c.offset = base + r.inputOffset;
    return fail(std::move(c));
  }
  planesReady_ = true;
  return true;
}

bool RecordReader::nextCompressed(RecordBatch& batch) {
  if (!planesReady_ && !loadCompressed()) return false;
  const uint64_t perBatch = std::max<uint64_t>(1, control_.chunkBytes / std::max<uint64_t>(header_.packedBytes, 1));
  const uint64_t count = std::min(perBatch, header_.pointCount - nextRecord_);
  batch.fields.assign(header_.fields.size(), FieldView{});
  for (size_t f = 0; f < header_.fields.size(); ++f) {
    const PcdField& field = header_.fields[f];
    if (field.isPadding()) continue;
    const uint64_t elementBytes = field.elementBytes();
    batch.fields[f] = FieldView{planes_.get() + field.planeOffset + nextRecord_ * elementBytes,
                                static_cast<size_t>(elementBytes)};
  }
  batch.first = nextRecord_;
  batch.count = static_cast<size_t>(count);
  nextRecord_ += count;
  return true;
}

// ---- ascii -------------------------------------------------------------------

int RecordReader::nextLine(std::string_view& line) {
  for (;;) {
    if (textScan_ < textEnd_) {
      const void* nl = std::memchr(text_.get() + textScan_, '\n', textEnd_ - textScan_);
      if (nl != nullptr) {
        const auto end = static_cast<size_t>(static_cast<const char*>(nl) - text_.get());
        line = std::string_view(text_.get() + textPos_, end - textPos_);
        textPos_ = textScan_ = end + 1;
        ++lineNo_;
        return 1;
      }
      textScan_ = textEnd_;
    }
    if (textEof_) {
      if (textPos_ < textEnd_) {
        line = std::string_view(text_.get() + textPos_, textEnd_ - textPos_);
        textPos_ = textScan_ = textEnd_;
        ++lineNo_;
        return 1;
      }
      return 0;
    }

    // Need more text: keep the unfinished line and append the next chunk.
    const size_t carry = textEnd_ - textPos_;
    if (carry > kMaxAsciiLineBytes) {
      fail(ReadError::make(ReadErrorCode::CorruptData, "line too long", lineNo_ + 1));
      return -1;
    }
    if (cancelled()) {
      fail(ReadError::make(ReadErrorCode::Cancelled));
      return -1;
    }
    const size_t chunk = control_.chunkBytes;
    if (textCapacity_ < carry + chunk) {
      const size_t capacity = std::max(carry + chunk, textCapacity_ * 2);
      auto grown = std::make_unique_for_overwrite<char[]>(capacity);
      if (carry > 0) std::memcpy(grown.get(), text_.get() + textPos_, carry);
      text_ = std::move(grown);
      textCapacity_ = capacity;
    } else if (carry > 0 && textPos_ > 0) {
      std::memmove(text_.get(), text_.get() + textPos_, carry);
    }
    textPos_ = 0;
    textEnd_ = carry;
    textScan_ = carry;

    ReadError error;
    const size_t got = readFile(textFileOffset_, text_.get() + textEnd_, chunk, error);
    if (!error.ok()) {
      fail(std::move(error));
      return -1;
    }
    textFileOffset_ += got;
    textEnd_ += got;
    if (got < chunk) textEof_ = true;
    chunkDone();
  }
}

int RecordReader::parseAsciiLine(std::string_view line, uint8_t* record) {
  const size_t maxTokens = slotsWithPadding_.size();
  tokens_.clear();
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && isBlank(line[i])) ++i;
    if (i >= line.size()) break;
    size_t j = i;
    while (j < line.size() && !isBlank(line[j])) ++j;
    if (tokens_.size() == maxTokens) {  // too many values on this line
      fail(ReadError::make(ReadErrorCode::CorruptData, std::to_string(maxTokens + 1), lineNo_));
      return -1;
    }
    tokens_.push_back(line.substr(i, j - i));
    i = j;
  }
  if (tokens_.empty()) return 0;

  // PCL's reader expects tokens for "_" fields; PCL's writer leaves them out.
  // Accept both.
  const std::vector<TokenSlot>* slots = nullptr;
  if (tokens_.size() == slotsWithPadding_.size()) slots = &slotsWithPadding_;
  else if (tokens_.size() == slotsWithoutPadding_.size()) slots = &slotsWithoutPadding_;
  if (slots == nullptr) {
    fail(ReadError::make(ReadErrorCode::CorruptData, std::to_string(tokens_.size()), lineNo_));
    return -1;
  }

  for (size_t t = 0; t < tokens_.size(); ++t) {
    const TokenSlot slot = (*slots)[t];
    if (!needed_[slot.field]) continue;
    const PcdField& field = header_.fields[slot.field];
    if (field.isPadding()) continue;
    uint8_t* dst = record + field.recordOffset + uint64_t{slot.element} * field.size;
    if (!parseAsciiValue(tokens_[t], field.type, packedColor_[slot.field] != 0, dst)) {
      fail(ReadError::make(ReadErrorCode::CorruptData, std::string(tokens_[t].substr(0, 64)), lineNo_));
      return -1;
    }
  }
  return 1;
}

bool RecordReader::nextAscii(RecordBatch& batch) {
  const uint64_t recordBytes = header_.recordBytes;
  const uint64_t perBatch = std::max<uint64_t>(1, control_.chunkBytes / recordBytes);
  const uint64_t capacity = std::min(perBatch, header_.pointCount - nextRecord_);
  ensureRecordBuffer(static_cast<size_t>(capacity * recordBytes), true);

  uint64_t produced = 0;
  while (produced < capacity) {
    std::string_view line;
    const int got = nextLine(line);
    if (got < 0) return false;
    if (got == 0) break;
    const int parsed = parseAsciiLine(line, records_.get() + produced * recordBytes);
    if (parsed < 0) return false;
    if (parsed > 0) ++produced;
  }
  if (produced == 0) {
    ReadError t = ReadError::make(ReadErrorCode::Truncated);
    t.offset = textFileOffset_;
    t.line = lineNo_;
    return fail(std::move(t));
  }

  interleavedViews(batch, records_.get());
  batch.first = nextRecord_;
  batch.count = static_cast<size_t>(produced);
  nextRecord_ += produced;
  return true;
}

}  // namespace pointloom::io
