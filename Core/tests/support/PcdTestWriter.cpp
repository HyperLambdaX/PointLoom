#include "support/PcdTestWriter.hpp"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

extern "C" {
#include "lzf.h"
}

namespace pointloom::test {
namespace {

namespace fs = std::filesystem;

/// Appends to a string, or streams to a FILE in 4 MB pieces.
class Out {
 public:
  explicit Out(std::string* target) : string_(target) {}
  explicit Out(std::FILE* target) : file_(target) {}
  ~Out() { flush(); }
  Out(const Out&) = delete;
  Out& operator=(const Out&) = delete;

  void append(const void* data, size_t n) {
    buffer_.append(static_cast<const char*>(data), n);
    if (buffer_.size() >= (size_t{4} << 20)) flush();
  }
  void append(const std::string& s) { append(s.data(), s.size()); }
  void flush() {
    if (buffer_.empty()) return;
    if (string_ != nullptr) string_->append(buffer_);
    else if (std::fwrite(buffer_.data(), 1, buffer_.size(), file_) != buffer_.size()) throw std::runtime_error("write");
    buffer_.clear();
  }

 private:
  std::string* string_ = nullptr;
  std::FILE* file_ = nullptr;
  std::string buffer_;
};

bool isPackedColor(const TestField& f) { return f.type == 'F' && f.size == 4 && (f.name == "rgb" || f.name == "rgba"); }
bool isPadding(const TestField& f) { return f.name == "_"; }

template <typename T>
void appendRaw(std::string& dst, T v) {
  char bytes[sizeof(T)];
  std::memcpy(bytes, &v, sizeof(T));
  dst.append(bytes, sizeof(T));
}

void appendBinary(std::string& dst, const TestField& f, double v) {
  switch (f.type) {
    case 'F':
      if (f.size == 4) {
        if (isPackedColor(f)) {
          appendRaw(dst, static_cast<uint32_t>(v));
        } else {
          appendRaw(dst, static_cast<float>(v));
        }
      } else {
        appendRaw(dst, v);
      }
      return;
    case 'I': {
      const auto iv = static_cast<int64_t>(v);
      if (f.size == 1) appendRaw(dst, static_cast<int8_t>(iv));
      else if (f.size == 2) appendRaw(dst, static_cast<int16_t>(iv));
      else if (f.size == 4) appendRaw(dst, static_cast<int32_t>(iv));
      else appendRaw(dst, iv);
      return;
    }
    default: {
      const auto uv = static_cast<uint64_t>(v);
      if (f.size == 1) appendRaw(dst, static_cast<uint8_t>(uv));
      else if (f.size == 2) appendRaw(dst, static_cast<uint16_t>(uv));
      else if (f.size == 4) appendRaw(dst, static_cast<uint32_t>(uv));
      else appendRaw(dst, uv);
      return;
    }
  }
}

std::string asciiToken(const TestField& f, double v, bool packedAsFloat) {
  char buf[64];
  if (f.type == 'F') {
    if (isPackedColor(f)) {
      const auto bits = static_cast<uint32_t>(v);
      if (!packedAsFloat) {
        std::snprintf(buf, sizeof(buf), "%u", bits);
        return buf;
      }
      float x;
      std::memcpy(&x, &bits, 4);
      v = x;
    }
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    if (f.size == 4) std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(static_cast<float>(v)));
    else std::snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
  }
  if (f.type == 'I') std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
  else std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(v));
  return buf;
}

const char* formatName(io::PcdDataFormat f) {
  switch (f) {
    case io::PcdDataFormat::Ascii: return "ascii";
    case io::PcdDataFormat::Binary: return "binary";
    case io::PcdDataFormat::BinaryCompressed: return "binary_compressed";
  }
  return "?";
}

std::string makeHeader(const PcdSpec& spec) {
  const char* nl = spec.crlf ? "\r\n" : "\n";
  std::ostringstream h;
  h << "# .PCD v0.7 - Point Cloud Data file format" << nl;
  if (spec.writeVersion) h << "VERSION 0.7" << nl;
  h << "FIELDS";
  for (const TestField& f : spec.fields) h << ' ' << f.name;
  h << nl << "SIZE";
  for (const TestField& f : spec.fields) h << ' ' << f.size;
  h << nl << "TYPE";
  for (const TestField& f : spec.fields) h << ' ' << f.type;
  h << nl;
  if (spec.writeCount) {
    h << "COUNT";
    for (const TestField& f : spec.fields) h << ' ' << f.count;
    h << nl;
  }
  if (spec.writeWidthHeight) h << "WIDTH " << spec.width << nl << "HEIGHT " << spec.height << nl;
  h << "VIEWPOINT " << spec.viewpoint << nl;
  if (spec.writePoints) h << "POINTS " << spec.pointCount() << nl;
  for (const std::string& line : spec.extraHeaderLines) h << line << nl;
  h << "DATA " << formatName(spec.format) << nl;
  return h.str();
}

void writeBody(Out& out, const PcdSpec& spec, const ValueFn& value) {
  const uint64_t n = spec.pointCount();
  switch (spec.format) {
    case io::PcdDataFormat::Binary: {
      std::string record;
      for (uint64_t i = 0; i < n; ++i) {
        record.clear();
        for (size_t f = 0; f < spec.fields.size(); ++f) {
          const TestField& field = spec.fields[f];
          for (uint32_t e = 0; e < field.count; ++e) appendBinary(record, field, isPadding(field) ? 0.0 : value(i, f, e));
        }
        out.append(record);
      }
      return;
    }
    case io::PcdDataFormat::Ascii: {
      const std::string nl = spec.crlf ? "\r\n" : "\n";
      std::string line;
      for (uint64_t i = 0; i < n; ++i) {
        line.clear();
        for (size_t f = 0; f < spec.fields.size(); ++f) {
          const TestField& field = spec.fields[f];
          if (isPadding(field) && !spec.asciiPaddingTokens) continue;
          for (uint32_t e = 0; e < field.count; ++e) {
            if (!line.empty()) line += ' ';
            line += isPadding(field) ? std::string("0") : asciiToken(field, value(i, f, e), spec.asciiPackedColorAsFloat);
          }
        }
        line += nl;
        out.append(line);
      }
      return;
    }
    case io::PcdDataFormat::BinaryCompressed: {
      std::string planes;
      for (size_t f = 0; f < spec.fields.size(); ++f) {
        const TestField& field = spec.fields[f];
        if (isPadding(field)) continue;  // PCL: padding takes no space here
        for (uint64_t i = 0; i < n; ++i) {
          for (uint32_t e = 0; e < field.count; ++e) appendBinary(planes, field, value(i, f, e));
        }
      }
      const std::string compressed = lzfCompress(planes);
      const auto compressedSize = static_cast<uint32_t>(compressed.size());
      const auto uncompressedSize = static_cast<uint32_t>(planes.size());
      out.append(&compressedSize, 4);
      out.append(&uncompressedSize, 4);
      out.append(compressed);
      return;
    }
  }
}

}  // namespace

std::string buildPcd(const PcdSpec& spec, const ValueFn& value) {
  std::string result;
  {
    Out out(&result);
    out.append(makeHeader(spec));
    writeBody(out, spec, value);
  }
  return result;
}

void writePcd(const fs::path& path, const PcdSpec& spec, const ValueFn& value) {
  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) throw std::runtime_error("cannot create " + path.string());
  {
    Out out(file);
    out.append(makeHeader(spec));
    writeBody(out, spec, value);
  }
  std::fclose(file);
}

void writeBytes(const fs::path& path, const std::string& bytes) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  if (!f) throw std::runtime_error("cannot write " + path.string());
}

std::string readBytes(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void bumpModificationTime(const fs::path& path) {
  fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(7));
}

std::string lzfCompress(const std::string& data) {
  if (data.empty()) return {};
  std::string out(data.size() + data.size() / 16 + 64, '\0');
  const unsigned int n = lzf_compress(data.data(), static_cast<unsigned int>(data.size()), out.data(),
                                      static_cast<unsigned int>(out.size()));
  if (n == 0) throw std::runtime_error("lzf_compress failed");
  out.resize(n);
  return out;
}

TempDir::TempDir() {
  static std::atomic<uint64_t> counter{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  path_ = fs::temp_directory_path() / ("pointloom-test-" + std::to_string(::getpid()) + "-" +
                                       std::to_string(counter.fetch_add(1)) + "-" + std::to_string(ticks));
  fs::create_directories(path_);
}

TempDir::~TempDir() {
  std::error_code ec;
  fs::remove_all(path_, ec);
}

}  // namespace pointloom::test
