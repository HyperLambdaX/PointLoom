# Contributing to PointLoom

Bug reports, questions and pull requests are welcome.

## Reporting a problem

Open an issue with the PointLoom version, the macOS version, the Mac model,
and the format and approximate size of the file involved. Please do not attach
data you are not allowed to share; a file made with a generator or a public
sample that shows the same problem is ideal.

For security problems see [SECURITY.md](SECURITY.md).

## Building and testing

The README lists the requirements and the commands. Before sending a change,
run what CI runs:

```sh
scripts/check_core_purity.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DPOINTLOOM_WERROR=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
xcodegen generate
xcodebuild test -project PointLoom.xcodeproj -scheme PointLoom -destination 'platform=macOS'
```

The app tests open windows and send events to them, so leave the Mac alone
while they run.

The core also builds and tests on its own, without Metal:
`cmake -S Core -B build-core-only && cmake --build build-core-only -j &&
ctest --test-dir build-core-only --output-on-failure`. Regenerating the test
fixtures needs extra tools; see `Core/tests/fixtures/README.md`.

## Packaging

`scripts/package_dmg.sh` builds the Release app, signs it ad hoc and writes a
disk image and its SHA-256 file to `dist/`. Images built this way end in
`-adhoc.dmg`. Published images come from the release workflow
(`.github/workflows/release.yml`), which runs on a version tag; pushing a
`ci/release-*` branch builds a release candidate the same way.
`scripts/package_dmg.sh --notarize` signs with a Developer ID and notarizes
the image; releases do not use it yet.

## Ground rules

- `PointLoomCore` is plain C++20 with no Apple SDK, no GPU API and no Swift.
  Metal code belongs in `PointLoomMetal`, Swift interop in
  `PointLoomMacBridge`, and both depend on the core, never the reverse.
  `scripts/check_core_purity.sh` enforces this.
- World coordinates are doubles. Only differences may be converted to float.
- Parsing code checks bounds and overflow and reads binary values with
  `memcpy`. PointLoom never modifies a point cloud file.
- Add a test with every fix and feature. Tests use generated data or the
  small fixtures in `Core/tests/fixtures/`.
- No new dependencies without discussing them first. Third-party code lives
  in `third_party/` at a fixed version. Do not copy code from GPL projects.
- Code, comments and commit messages are in English. Commit subjects are
  short imperative sentences.

Comments refer to sections of the design specification (`SPEC 8.1`) and to
decision records (`ADR-017`). Those documents are kept outside this
repository. Ask in an issue if a reference needs explaining.

## How changes land

This repository is published from the maintainer's development tree. An
accepted pull request is applied there and appears here with the next
update, so it is closed rather than merged with the button, and the commit
that lands may differ from yours. You are credited in the changelog.

By contributing you agree that your work is released under the
[MIT License](LICENSE).
