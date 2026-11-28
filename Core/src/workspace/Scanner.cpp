#include "workspace/Scanner.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>

namespace pointloom::workspace {
namespace {

namespace fs = std::filesystem;

bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
  if (s.size() < suffix.size()) return false;
  for (size_t i = 0; i < suffix.size(); ++i) {
    char c = s[s.size() - suffix.size() + i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != suffix[i]) return false;
  }
  return true;
}

}  // namespace

bool hasPcdExtension(std::string_view fileName) noexcept {
  return fileName.size() > 4 && endsWithIgnoreCase(fileName, ".pcd");
}

bool isPackageDirectory(std::string_view name) noexcept {
  static constexpr std::string_view kPackages[] = {
      ".app",      ".bundle",       ".framework",     ".plugin",     ".kext",     ".appex",
      ".xpc",      ".photoslibrary", ".musiclibrary", ".tvlibrary",  ".fcpbundle", ".imovielibrary",
      ".xcodeproj", ".xcworkspace",  ".playground",   ".rtfd",       ".pages",    ".numbers",
      ".key",      ".scptd",        ".prefpane",     ".qlgenerator", ".mdimporter", ".saver",
  };
  return std::any_of(std::begin(kPackages), std::end(kPackages),
                     [&](std::string_view ext) { return endsWithIgnoreCase(name, ext); });
}

void walkFolder(const fs::path& root, const std::atomic<bool>& cancel, size_t batchSize, const ListingSink& sink) {
  std::vector<ListedFile> batch;
  batch.reserve(batchSize);
  bool complete = true;
  std::error_code ec;
  auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
  if (ec) complete = false;
  for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (cancel.load(std::memory_order_relaxed)) {
      complete = false;
      break;
    }
    const fs::directory_entry& entry = *it;
    const std::string name = entry.path().filename().string();
    std::error_code typeError;
    const bool isLink = entry.is_symlink(typeError);
    const bool isDirectory = entry.is_directory(typeError);  // follows links
    if (name.empty() || name[0] == '.') {
      if (isDirectory && !isLink) it.disable_recursion_pending();
      continue;
    }
    if (isDirectory) {
      if (!isLink && isPackageDirectory(name)) it.disable_recursion_pending();
      continue;  // links to directories are not followed (the iterator's default)
    }
    if (!hasPcdExtension(name) || !entry.is_regular_file(typeError)) continue;
    ListedFile file;
    file.relativePath = entry.path().lexically_relative(root).generic_string();
    file.size = entry.file_size(typeError);
    const auto mtime = entry.last_write_time(typeError);
    if (!typeError) {
      file.mtimeNs = static_cast<int64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count());
    }
    batch.push_back(std::move(file));
    if (batch.size() >= batchSize) {
      sink(std::move(batch), false, true);
      batch = {};
      batch.reserve(batchSize);
    }
  }
  if (ec) complete = false;
  sink(std::move(batch), true, complete);
}

HeaderReadResult readHeaderFor(FileId id, const fs::path& path) {
  HeaderReadResult r;
  r.id = id;
  auto header = std::make_shared<io::PcdHeader>();
  r.error = io::readPcdHeader(path, *header);
  r.revision = header->revision;
  if (r.error.ok()) r.header = std::move(header);
  return r;
}

}  // namespace pointloom::workspace
