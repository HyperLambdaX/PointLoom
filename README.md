# Pointloom

A lightweight, high-performance point cloud viewer for macOS.

Open a folder and flip through point clouds with ↑/↓ like photos in Finder;
overlay an algorithm's output on the raw scan when you need to compare; and
the camera always orbits the cloud you are actually looking at, even when
clouds sit kilometres apart at UTM-scale coordinates.

> **Status:** early development. Milestones M0–M5 (the first complete
> version) are done: PCD reading (ascii, binary, binary_compressed), folder
> browsing with search and ↑/↓, camera and rendering (five colour modes,
> picking the pivot with P or a double-click, smart framing when switching
> files), loading with a cache, prefetching of the neighbouring files, a peak
> memory budget, a point budget while the camera moves, an Inspector and a
> performance panel, and an overlay mode (O) with per-file display toggles
> in which the camera orbits the active cloud. M6 adds LAS 1.2–1.4 (point
> formats 0–10, with the file's coordinate system and units shown, never
> reprojected); LAZ files are listed but not read yet.

## Architecture

| Target | Language | Role |
|---|---|---|
| `PointloomCore` (`Core/`) | C++20 | All domain logic: workspace, camera math, loading, input semantics, render scene description. No Apple SDK, no GPU API. |
| `PointloomMetal` (`Metal/`) | C++ + [metal-cpp](https://github.com/apple/metal-cpp) | GPU memory, pipelines and drawing. |
| `PointloomMacBridge` (`MacBridge/`) | Objective-C++ | Swift interop and the MTKView renderer entry point. |
| App (`App/`) | SwiftUI + a little AppKit | Windows, menus, input capture, text formatting. |

World coordinates are kept in double precision; each cloud has its own origin
and float32 local coordinates, and rendering is camera-relative, so clouds at
coordinates like (500000, 3500000) render without jitter.

## Building

Requirements:

- macOS 15 or later on Apple Silicon
- Xcode 26 or later, with the Metal Toolchain
  (Xcode ▸ Settings ▸ Components, or `xcodebuild -downloadComponent MetalToolchain`)
- CMake 3.24 or later and [XcodeGen](https://github.com/yonaskolb/XcodeGen)
  (`brew install cmake xcodegen`)

Optional, only to regenerate the test fixtures in `Core/tests/fixtures/`: PCL
(`brew install pcl`) and [uv](https://docs.astral.sh/uv/). A normal build and
the tests do not need them.

All third-party code is vendored in `third_party/` directories; the build does
not need network access.

```sh
git clone https://github.com/HyperLambdaX/PointLoom.git
cd PointLoom

# Core, Metal backend and bridge: build and run the tests
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build --output-on-failure

# The app (regenerate the Xcode project after changing project.yml or adding files)
xcodegen generate
xcodebuild -project Pointloom.xcodeproj -scheme Pointloom -configuration Debug build
xcodebuild test -project Pointloom.xcodeproj -scheme Pointloom -destination 'platform=macOS'
```

The core can also be built on its own, without Metal:

```sh
cmake -S Core -B build-core-only
cmake --build build-core-only -j
ctest --test-dir build-core-only --output-on-failure
```

## Documentation

- `SPEC.md` – requirements and architecture (Chinese)
- `docs/adr/` – architecture decision records (Chinese)
- `docs/perf.md` – measured performance

## License

To be decided before the first release.
