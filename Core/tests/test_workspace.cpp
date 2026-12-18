// Workspace building blocks (SPEC 8.3): natural sort, search, folder scan and
// the file model with stable FileIds.

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include "support/PcdTestWriter.hpp"
#include "workspace/NaturalSort.hpp"
#include "workspace/Scanner.hpp"
#include "workspace/Search.hpp"
#include "workspace/Workspace.hpp"

using namespace pointloom;
using namespace pointloom::workspace;
using pointloom::test::TempDir;

namespace fs = std::filesystem;

TEST_CASE("Natural sort orders like Finder", "[workspace][sort]") {
  std::vector<std::string> names = {"T10.pcd", "t2.pcd", "T1.pcd",  "scan_100.pcd", "scan_20.pcd",
                                    "b/a.pcd", "a.pcd",  "A.pcd",   "x002.pcd",     "x2.pcd",
                                    "x1.pcd",  "中文.pcd", "z.pcd",   "a10b2.pcd",    "a10b10.pcd"};
  std::sort(names.begin(), names.end(), naturalLess);
  const std::vector<std::string> expected = {"A.pcd",    "a.pcd",      "a10b2.pcd",   "a10b10.pcd", "b/a.pcd",
                                             "scan_20.pcd", "scan_100.pcd", "T1.pcd",   "t2.pcd",     "T10.pcd",
                                             "x1.pcd",   "x2.pcd",     "x002.pcd",    "z.pcd",      "中文.pcd"};
  CHECK(names == expected);
  CHECK(naturalCompare("T2", "T10") < 0);
  CHECK(naturalCompare("abc", "ABC") != 0);  // still a total order
  CHECK(naturalCompare("same", "same") == 0);
  CHECK(naturalCompare("file", "file1") < 0);
  CHECK(naturalCompare("99999999999999999999999", "100000000000000000000000") < 0);  // longer than 64 bits
}

TEST_CASE("Search: keywords, case, Chinese, match ranges", "[workspace][search]") {
  const SearchQuery q = parseQuery("  Wire  RESULT\t");
  REQUIRE(q.keywords == std::vector<std::string>{"wire", "result"});
  CHECK(matchesAll(q, "day1/wire_result_v2.pcd"));
  CHECK_FALSE(matchesAll(q, "day1/wire_raw.pcd"));
  CHECK(matchesAll(parseQuery(""), "anything.pcd"));
  CHECK(parseQuery(" \t ").empty());

  // Matches anywhere in the relative path, highlights only in the file name.
  CHECK(matchesAll(parseQuery("day1 raw"), "day1/wire_raw.pcd"));
  const std::vector<MatchRange> r = nameMatches(parseQuery("Wire result"), "Wire_Result_wire.pcd");
  REQUIRE(r.size() == 3);
  CHECK((r[0].begin == 0 && r[0].end == 4));
  CHECK((r[1].begin == 5 && r[1].end == 11));
  CHECK((r[2].begin == 12 && r[2].end == 16));
  // Overlapping keywords merge.
  const std::vector<MatchRange> merged = nameMatches(parseQuery("abc bcd"), "xabcdx.pcd");
  REQUIRE(merged.size() == 1);
  CHECK((merged[0].begin == 1 && merged[0].end == 5));

  // Chinese: byte for byte, UTF-8 byte offsets; the ideographic space separates too.
  const SearchQuery zh = parseQuery("杆塔\xE3\x80\x80导线");
  REQUIRE(zh.keywords.size() == 2);
  CHECK(matchesAll(zh, "线路/杆塔_导线.pcd"));
  CHECK_FALSE(matchesAll(zh, "线路/杆塔.pcd"));
  const std::vector<MatchRange> zr = nameMatches(parseQuery("导线"), "杆塔_导线.pcd");
  REQUIRE(zr.size() == 1);
  CHECK((zr[0].begin == 7 && zr[0].end == 13));
}

TEST_CASE("Folder scan: point cloud files only, no hidden entries, packages or linked folders", "[workspace][scan]") {
  TempDir dir;
  const fs::path root = dir.path();
  auto touch = [](const fs::path& p) {
    fs::create_directories(p.parent_path());
    test::writeBytes(p, "x");
  };
  touch(root / "a.pcd");
  touch(root / "B.PCD");
  touch(root / "notes.txt");
  touch(root / "scan.las");
  touch(root / "tile.LAZ");
  touch(root / "scan.las.bak");
  touch(root / "sub" / "deeper" / "c.Pcd");
  touch(root / ".hidden.pcd");
  touch(root / ".git" / "d.pcd");
  touch(root / "Viewer.app" / "Contents" / "e.pcd");
  touch(root / "lib.photoslibrary" / "f.pcd");
  touch(root / "outside" / "g.pcd");
  fs::create_directory_symlink(root / "outside", root / "linked_dir");
  fs::create_symlink(root / "a.pcd", root / "link_to_a.pcd");
  fs::create_directory_symlink(root, root / "sub" / "loop");  // a cycle, never followed

  std::atomic<bool> cancel{false};
  std::vector<std::string> found;
  bool sawDone = false;
  walkFolder(root, cancel, 2, [&](std::vector<ListedFile>&& batch, bool done, bool complete) {
    for (const ListedFile& f : batch) found.push_back(f.relativePath);
    if (done) {
      sawDone = true;
      CHECK(complete);
    }
  });
  REQUIRE(sawDone);
  std::sort(found.begin(), found.end());
  CHECK(found == std::vector<std::string>{"B.PCD", "a.pcd", "link_to_a.pcd", "outside/g.pcd", "scan.las", "sub/deeper/c.Pcd",
                                          "tile.LAZ"});

  CHECK(io::hasCloudExtension("x.PcD"));
  CHECK_FALSE(io::hasCloudExtension(".pcd"));
  CHECK_FALSE(io::hasCloudExtension("x.pcd.txt"));
  CHECK(io::hasCloudExtension("x.Las"));
  CHECK(io::hasCloudExtension("x.laz"));
  CHECK_FALSE(io::hasCloudExtension(".las"));
  CHECK(io::hasLasExtension("x.LAZ"));
  CHECK_FALSE(io::hasLasExtension("x.pcd"));
  CHECK(isPackageDirectory("Thing.APP"));
  CHECK_FALSE(isPackageDirectory("scan.v2"));

  // A cancelled walk ends with done = true, complete = false.
  std::atomic<bool> cancelled{true};
  bool incomplete = false;
  walkFolder(root, cancelled, 100, [&](std::vector<ListedFile>&&, bool done, bool complete) {
    if (done) incomplete = !complete;
  });
  CHECK(incomplete);
}

TEST_CASE("Workspace: stable FileIds, refresh merge, navigation and search", "[workspace][model]") {
  Workspace w;
  w.reset(WorkspaceKind::Folder, "/data");
  const std::vector<FileId> first = w.addListed({{"T10.pcd", 10, 1}, {"T2.pcd", 20, 1}, {"sub/x.pcd", 30, 1}});
  REQUIRE(first.size() == 3);
  REQUIRE(w.navigation().size() == 3);
  const FileId t2 = w.idForRelativePath("T2.pcd");
  const FileId t10 = w.idForRelativePath("T10.pcd");
  const FileId x = w.idForRelativePath("sub/x.pcd");
  CHECK(w.navigation() == std::vector<FileId>{x, t2, t10});  // natural order: "sub" < "T2" < "T10"
  CHECK(w.find(x)->subfolder == "sub");
  CHECK(w.find(x)->name == "x.pcd");
  CHECK(w.absolutePath(*w.find(x)) == fs::path("/data/sub/x.pcd"));
  // Adding the same files again changes nothing.
  CHECK(w.addListed({{"T2.pcd", 20, 1}}).empty());

  // Navigation stops at both ends.
  CHECK(w.neighbor(x, -1) == x);
  CHECK(w.neighbor(x, +1) == t2);
  CHECK(w.neighbor(t10, +1) == t10);
  CHECK(w.neighbor(0, +1) == x);
  CHECK(w.neighbor(0, -1) == t10);

  // Refresh: a new file, a removed file, a changed file; ids are kept.
  const std::vector<FileId> before = w.navigation();
  const Workspace::MergeResult r = w.mergeListing({{"T2.pcd", 20, 1}, {"sub/x.pcd", 31, 2}, {"T3.pcd", 5, 1}});
  REQUIRE(r.added.size() == 1);
  CHECK(r.removed == std::vector<FileId>{t10});
  CHECK(r.changed == std::vector<FileId>{x});
  CHECK(w.idForRelativePath("T2.pcd") == t2);
  CHECK(w.find(t10) == nullptr);
  const FileId t3 = w.idForRelativePath("T3.pcd");
  CHECK(w.navigation() == std::vector<FileId>{x, t2, t3});
  // The removed file's replacement: the next remaining one, else the previous one.
  CHECK(w.replacementFor(t10, before, w.navigation()) == t2);
  CHECK(w.replacementFor(x, before, std::vector<FileId>{t2, t10}) == t2);
  CHECK(w.replacementFor(x, std::vector<FileId>{t2, x}, std::vector<FileId>{t2}) == t2);
  CHECK(w.replacementFor(x, std::vector<FileId>{x}, std::vector<FileId>{}) == 0);

  // A file that comes back after being removed gets its old id again.
  w.mergeListing({{"T2.pcd", 20, 1}, {"T10.pcd", 10, 1}, {"T3.pcd", 5, 1}, {"sub/x.pcd", 31, 2}});
  CHECK(w.idForRelativePath("T10.pcd") == t10);

  // Search filters the navigation list and records the name matches.
  w.setQuery("t1");
  CHECK(w.navigation() == std::vector<FileId>{t10});
  CHECK(w.navigationIndex(t2) == -1);
  REQUIRE(w.find(t10)->matches.size() == 1);
  w.setQuery("sub");
  CHECK(w.navigation() == std::vector<FileId>{x});  // path match
  CHECK(w.find(x)->matches.empty());                 // nothing to highlight in the name
  w.setQuery("");
  CHECK(w.navigation().size() == 4);

  // A new workspace never reuses ids.
  const uint64_t revision = w.revision();
  w.reset(WorkspaceKind::Folder, "/other");
  CHECK(w.revision() > revision);
  const std::vector<FileId> other = w.addListed({{"T2.pcd", 1, 1}});
  REQUIRE(other.size() == 1);
  CHECK(other[0] != t2);
}

TEST_CASE("Workspace supports multiple folder groups and Added Files without losing external refs", "[workspace]") {
  Workspace w;
  w.reset(WorkspaceKind::Folder, "/tmp/Raw");
  const auto rawIds = w.addListed({{"001.pcd", 100, 1}, {"002.pcd", 200, 1}});
  REQUIRE(rawIds.size() == 2);
  CHECK(w.find(rawIds[0])->groupId == 1);
  CHECK(w.find(rawIds[0])->groupName == "Raw");

  // External file goes into "Added Files" group and is deduplicated by canonical path.
  bool existed = true;
  const FileId ext1 = w.addExternalFile({"001_wire.pcd", 50, 2}, "/tmp/Results/001_wire.pcd", &existed);
  CHECK_FALSE(existed);
  REQUIRE(w.find(ext1) != nullptr);
  CHECK(w.find(ext1)->groupName == "Added Files");

  const FileId dup = w.addExternalFile({"001_wire.pcd", 50, 2}, "/tmp/Results/001_wire.pcd", &existed);
  CHECK(existed);
  CHECK(dup == ext1);
  CHECK(w.fileCount() == 3);

  // Adding a second folder group creates a distinct group and keeps all existing entries.
  const uint32_t g2 = w.addFolderGroup("/tmp/Results2");
  CHECK(g2 != 1);
  const auto g2Ids = w.addListed({{"003.pcd", 300, 3}}, g2);
  REQUIRE(g2Ids.size() == 1);
  CHECK(w.find(g2Ids[0])->groupId == g2);
  CHECK(w.find(g2Ids[0])->groupName == "Results2");

  // Refreshing group 1 removes missing files in group 1 ONLY, never touching group 2 or Added Files.
  const auto merged = w.mergeListing({{"001.pcd", 100, 1}}, 1);
  CHECK(merged.removed == std::vector<FileId>{rawIds[1]});
  CHECK(w.find(ext1) != nullptr);
  CHECK(w.find(g2Ids[0]) != nullptr);
  CHECK(w.fileCount() == 3);

  // Removing the external file prunes the now-empty Added Files group.
  w.remove(ext1);
  CHECK(w.find(ext1) == nullptr);
  bool hasAddedGroup = false;
  for (const auto& g : w.groups()) {
    if (g.isAddedFiles) hasAddedGroup = true;
  }
  CHECK_FALSE(hasAddedGroup);
}
