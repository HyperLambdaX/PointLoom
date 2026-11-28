#pragma once

// Natural sort of relative paths, close to Finder (SPEC 8.3): ASCII letters
// compare case-insensitively, runs of digits compare by value ("T2" before
// "T10"), every other byte compares as unsigned UTF-8. No ICU.

#include <string_view>

namespace pointloom::workspace {

/// < 0, 0 or > 0. Total order: names equal under the rules above are ordered
/// by fewer leading zeros first, then by plain bytes.
int naturalCompare(std::string_view a, std::string_view b) noexcept;

inline bool naturalLess(std::string_view a, std::string_view b) noexcept { return naturalCompare(a, b) < 0; }

}  // namespace pointloom::workspace
