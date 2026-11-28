#pragma once

// File search (SPEC 8.3). v1 searches the relative path only: keywords are
// separated by spaces (ASCII space, tab, or the ideographic space U+3000 that
// Chinese input methods produce); every keyword must occur in the relative
// path (AND). ASCII letters match case-insensitively; other characters (for
// example Chinese) match byte for byte.

#include <string>
#include <string_view>
#include <vector>

#include "pointloom/Facade.hpp"

namespace pointloom::workspace {

struct SearchQuery {
  std::vector<std::string> keywords;  // ASCII-lowercased
  bool empty() const noexcept { return keywords.empty(); }
};

SearchQuery parseQuery(std::string_view utf8);

/// Every keyword occurs in `relativePath`.
bool matchesAll(const SearchQuery& query, std::string_view relativePath);

/// Where the keywords occur in the file name: UTF-8 byte ranges, sorted and
/// merged where they overlap or touch. For the App's highlighting.
std::vector<MatchRange> nameMatches(const SearchQuery& query, std::string_view name);

}  // namespace pointloom::workspace
