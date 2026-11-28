#include "workspace/Search.hpp"

#include <algorithm>

namespace pointloom::workspace {
namespace {

char fold(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string folded(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = fold(c);
  return out;
}

}  // namespace

SearchQuery parseQuery(std::string_view utf8) {
  SearchQuery q;
  std::string current;
  auto flush = [&] {
    if (!current.empty()) q.keywords.push_back(folded(current));
    current.clear();
  };
  for (size_t i = 0; i < utf8.size(); ++i) {
    const char c = utf8[i];
    if (c == ' ' || c == '\t') {
      flush();
      continue;
    }
    // U+3000 IDEOGRAPHIC SPACE = E3 80 80
    if (static_cast<unsigned char>(c) == 0xE3 && i + 2 < utf8.size() &&
        static_cast<unsigned char>(utf8[i + 1]) == 0x80 && static_cast<unsigned char>(utf8[i + 2]) == 0x80) {
      flush();
      i += 2;
      continue;
    }
    current.push_back(c);
  }
  flush();
  return q;
}

bool matchesAll(const SearchQuery& query, std::string_view relativePath) {
  if (query.empty()) return true;
  const std::string haystack = folded(relativePath);
  return std::all_of(query.keywords.begin(), query.keywords.end(),
                     [&](const std::string& k) { return haystack.find(k) != std::string::npos; });
}

std::vector<MatchRange> nameMatches(const SearchQuery& query, std::string_view name) {
  std::vector<MatchRange> ranges;
  if (query.empty()) return ranges;
  const std::string haystack = folded(name);
  for (const std::string& k : query.keywords) {
    for (size_t at = haystack.find(k); at != std::string::npos; at = haystack.find(k, at + k.size())) {
      ranges.push_back(MatchRange{static_cast<int32_t>(at), static_cast<int32_t>(at + k.size())});
    }
  }
  std::sort(ranges.begin(), ranges.end(), [](const MatchRange& a, const MatchRange& b) {
    return a.begin != b.begin ? a.begin < b.begin : a.end < b.end;
  });
  std::vector<MatchRange> merged;
  for (const MatchRange& r : ranges) {
    if (!merged.empty() && r.begin <= merged.back().end) {
      merged.back().end = std::max(merged.back().end, r.end);
    } else {
      merged.push_back(r);
    }
  }
  return merged;
}

}  // namespace pointloom::workspace
