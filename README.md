# PointLoom

[![CI](https://github.com/HyperLambdaX/PointLoom/actions/workflows/ci.yml/badge.svg)](https://github.com/HyperLambdaX/PointLoom/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A lightweight, high-performance point cloud viewer for macOS.

Open a folder and flip through point clouds with ↑/↓ like photos in Finder;
overlay an algorithm's output on the raw scan when you need to compare; and
the camera always orbits the cloud you are actually looking at, even when
clouds sit kilometres apart at UTM-scale coordinates.

<!-- Screenshots (dark and light canvas) go in docs/images/ and here. -->

> **Status:** pre-release (0.1.0). Every planned v1 feature is implemented;
> the final manual verification pass is still to come.

## Features

- **Formats**: PCD (ascii, binary, binary_compressed) and LAS 1.2–1.4 (point
  formats 0–10). The file's coordinate system and units are shown, never
  reprojected. LAZ files are listed but not read yet.
- **Browsing**: open a folder (searched recursively) or a single file; search
  by name; ↑/↓ to switch files; the neighbouring files are prefetched and
  recently viewed ones cached within a memory budget. The folder refreshes by
  itself when files are added, removed or rewritten (or press ⌘R).
- **Precision**: world coordinates stay in double precision; every cloud has
  its own origin and is rendered relative to the camera, so clouds at
  coordinates like (500000, 3500000) render without jitter.
- **Camera**: orbit, pan and zoom around a separate pivot; pick the pivot on a
  point (P or a double-click). Single mode frames each cloud by default.
  Choose Smart to compare nearby clouds or Keep View to lock the view
  across switches in Settings → Camera.
- **Overlay mode** (O): show several clouds at once with per-file toggles, for
  example an algorithm's result on top of its source scan. Drop files onto the
  canvas to add and overlay them, or onto the sidebar to add them to the list.
  Hover over a filename to see its path or right-click to show it in Finder.
- **Colours**: Height, Intensity, RGB, Label (ASPRS classes for LAS) and By
  Cloud; optional Eye-Dome Lighting brings out shape in uncoloured clouds; dark
  and light canvases.
- **Inspector** (⌥⌘I) with the file's fields, header, coordinate system and
  load timings, and a performance panel (⌥⌘P). After picking a point,
  Copy XYZ becomes available when the source read finishes. Check the
  precision label if the source record is unavailable.

## Download and first launch

PointLoom requires macOS 15 or later on Apple Silicon. It is developed on
macOS 27 and its automated tests run on macOS 26. On macOS 15 each release is
only checked to start and open a point cloud.

1. Download `PointLoom-<version>-macOS-arm64.dmg` from
   [Releases](https://github.com/HyperLambdaX/PointLoom/releases) when available.
2. Double-click the disk image. In the Finder window, drag **PointLoom** on
   the left into **Applications** on the right.
3. Wait for the copy to finish, eject the **PointLoom** volume in Finder,
   then open **PointLoom** from **Applications**.

PointLoom is not notarized by Apple yet, so macOS blocks it the first time
you open each new version:

1. When macOS says it cannot verify PointLoom, click **Done**.
2. Open **System Settings ▸ Privacy & Security**, scroll down to **Security**
   and click **Open Anyway** next to the message about PointLoom. The button
   is there for about an hour after the blocked launch.
3. Confirm when asked and enter your login password.

After that PointLoom opens like any other app. Alternatively, clear the
download quarantine flag in Terminal before the first launch:

```sh
xattr -dr com.apple.quarantine /Applications/PointLoom.app
```

Each release is built by GitHub Actions from its version tag. To check that a
download is the image built from this repository, verify its checksum and its
build provenance with the [GitHub CLI](https://cli.github.com):

```sh
shasum -a 256 -c PointLoom-<version>-macOS-arm64.dmg.sha256
gh attestation verify PointLoom-<version>-macOS-arm64.dmg -R HyperLambdaX/PointLoom
```

To uninstall, move PointLoom from Applications to the Trash. Its settings
can be removed with `defaults delete io.github.hyperlambdax.pointloom`.

## Keyboard and mouse

| Key | Action |
|---|---|
| ⌘O / ⇧⌘O | Open a folder / a point cloud file |
| ⌘R | Refresh all folder groups and individually opened or added files |
| ↑ / ↓ | Previous / next file (overlay mode: previous / next visible cloud) |
| ⌘↑ / ⌘↓ | Switch files and keep the view |
| ⇧⌘↑ | Browse the folder of the open file |
| ← / → | Rotate around the pivot (press for a step, hold to keep turning) |
| F / ⌥F / ⇧F | Fit the active cloud (robust bounds / full extent) / fit all visible clouds |
| R | Reset the view |
| P / ⇧P | Pick the pivot with a click / take the point at the screen centre |
| ⌥P | Reset the pivot to the active cloud’s centre without moving the view |
| 1–5 | Colour by Height, Intensity, RGB, Label, Cloud |
| + / − | Larger / smaller points |
| O | Single / overlay mode |
| H | Show / hide the HUD |
| ⌘F | Search |
| ⌥⌘I / ⌥⌘P | Inspector / performance panel |
| ⌘, | Settings |
| Esc | Cancel picking or the current load |

Drag to rotate, right-drag or Shift-drag to pan, scroll to zoom, and
double-click a point to make it the pivot. On a trackpad, swipe with two
fingers to rotate (with Shift to pan) and pinch to zoom. With two-finger
secondary click enabled, press down with two fingers and drag to pan.

Drop a file on the sidebar to add it to **Added Files**, or on the viewport
to overlay it. Dropping the same path again checks for changes and keeps
the active cloud and view. Automatic refresh and **⌘R** check each file's
size and modification time. They reload changed layers and remove deleted
ones. Opening a single file and adding another folder keeps the original
file's siblings out of the list.

**F**, **⌥F**, **⇧F** and **R** discard pending picks and deferred motion.
**⌥P** stops centring at the last drawn frame. The Inspector can finish
reading an accepted point's source coordinates without moving the pivot.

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
xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Debug build
xcodebuild test -project PointLoom.xcodeproj -scheme PointLoom -destination 'platform=macOS'
```

The core can also be built on its own, without Metal:

```sh
cmake -S Core -B build-core-only
cmake --build build-core-only -j
ctest --test-dir build-core-only --output-on-failure
```

### Packaging a disk image

Run these commands on macOS with Python 3 and the build tools above.
The script builds the Release app, checks the executable and licences,
then copies the app directly into a read-only disk image with a Retina
background and an Applications shortcut. It verifies the image, layout and
app signature before writing the DMG and its SHA-256 file to `dist/`.

```sh
scripts/package_dmg.sh                    # local test build ending in -adhoc.dmg
scripts/package_dmg.sh --background-only  # optional 1x and 2x TIFF preview
```

The app in the image is signed ad hoc with the hardened runtime and is not
notarized. Images built on your Mac end in `-adhoc.dmg` to keep them apart
from published ones, which the release workflow
(`.github/workflows/release.yml`) builds from a version tag.

With a Developer ID Application identity and a `notarytool` Keychain profile
named `PointLoom-Notary` (or set `POINTLOOM_NOTARY_PROFILE`), the following
command signs the app and image, submits the DMG to Apple, and staples and
validates the ticket. Releases do not use it yet.

```sh
scripts/package_dmg.sh --notarize
```

## Architecture

| Target | Language | Role |
|---|---|---|
| `PointLoomCore` (`Core/`) | C++20 | All domain logic: workspace, camera math, loading, input semantics, render scene description. No Apple SDK, no GPU API. |
| `PointLoomMetal` (`Metal/`) | C++ + [metal-cpp](https://github.com/apple/metal-cpp) | GPU memory, pipelines and drawing. |
| `PointLoomMacBridge` (`MacBridge/`) | Objective-C++ | Swift interop and the MTKView renderer entry point. |
| App (`App/`) | SwiftUI + a little AppKit | Windows, menus, input capture, text formatting. |

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for how to report problems and send
changes, [SECURITY.md](SECURITY.md) for security reports and
[CHANGELOG.md](CHANGELOG.md) for what each release contains.

## License

PointLoom is released under the [MIT License](LICENSE).

It includes the following third-party code, each under its own licence (the
app carries the full texts: Help ▸ Third-Party Notices):

| Library | Licence | Used for |
|---|---|---|
| [fast_float](https://github.com/fastfloat/fast_float) | MIT / Apache-2.0 / BSL-1.0 | ASCII PCD parsing |
| [Turbo colormap](https://gist.github.com/mikhailov-work/6a308c20e494d9e0ccc29036b28faa7a) | Apache-2.0 | the Height colour ramp |
| [metal-cpp](https://github.com/apple/metal-cpp) | Apache-2.0 | the Metal backend |
| [Catch2](https://github.com/catchorg/Catch2) | BSL-1.0 | tests only |
| [liblzf](http://software.schmorp.de/pkg/liblzf.html) | BSD-2-Clause | tests only |
