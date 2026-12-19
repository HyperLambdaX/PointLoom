# PointLoom

[![CI](https://github.com/HyperLambdaX/PointLoom/actions/workflows/ci.yml/badge.svg)](https://github.com/HyperLambdaX/PointLoom/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A lightweight, high-performance point cloud viewer for macOS.

Open a folder and flip through point clouds with ↑/↓ like photos in Finder,
overlay an algorithm's output on the raw scan to compare them, and orbit the
cloud you are looking at, even when clouds sit kilometres apart at UTM-scale
coordinates.

![A suspension bridge point cloud coloured by height on the dark canvas](docs/images/pointloom-dark.png)

![A city point cloud in RGB on the light canvas with the inspector open](docs/images/pointloom-light.png)

> No release has been published yet. Version 0.1.0 is in final testing.

## Features

- **Formats**: PCD (ascii, binary, binary_compressed) and LAS 1.2–1.4. LAZ
  files are listed but not read yet.
- **Browsing**: open a folder or a single file, search by name and switch
  with ↑/↓. Neighbouring files are preloaded and the list follows changes on
  disk.
- **Precision**: world coordinates stay in double precision, so clouds at
  coordinates like (500000, 3500000) render without jitter. Coordinate
  systems and units are shown, never reprojected.
- **Overlay**: show several clouds at once, for example an algorithm's result
  on its source scan. Drop files or folders onto the window to add them.
- **Colours**: height, intensity, RGB, label or one colour per cloud, with
  optional Eye-Dome Lighting on dark and light canvases.
- **Inspector**: fields, header, coordinate system, load timings and the
  full-precision coordinates of a picked point.

## Install

PointLoom requires macOS 15 or later on Apple Silicon. It is mainly tested on
macOS 26 and 27.

1. Download `PointLoom-<version>-macOS-arm64.dmg` from
   [Releases](https://github.com/HyperLambdaX/PointLoom/releases).
2. Open the disk image and drag **PointLoom** into **Applications**.
3. PointLoom is not notarized by Apple yet, so macOS blocks the first launch
   of each version. Click **Done**, open **System Settings ▸ Privacy &
   Security**, click **Open Anyway** next to the message about PointLoom and
   confirm with your password. The button is there for about an hour.

<details>
<summary>Other ways to allow, verify and remove it</summary>

Instead of step 3 you can clear the download quarantine flag in Terminal:

```sh
xattr -dr com.apple.quarantine /Applications/PointLoom.app
```

Each release is built by GitHub Actions from its version tag. Check a
download against its checksum and build provenance with the
[GitHub CLI](https://cli.github.com):

```sh
shasum -a 256 -c PointLoom-<version>-macOS-arm64.dmg.sha256
gh attestation verify PointLoom-<version>-macOS-arm64.dmg -R HyperLambdaX/PointLoom
```

To uninstall, move PointLoom to the Trash. Its settings can be removed with
`defaults delete io.github.hyperlambdax.pointloom`.

</details>

## Keyboard and mouse

| Key | Action |
|---|---|
| ⌘O / ⇧⌘O | Open a folder / a file |
| ↑ / ↓ | Previous / next file |
| ⌘↑ / ⌘↓ | Switch files and keep the view |
| ← / → | Rotate around the pivot |
| F / ⇧F | Fit the active cloud / all visible clouds |
| R | Reset the view |
| P / ⌥P | Pick the pivot on a point / reset it |
| 1–5 | Colour by height, intensity, RGB, label, cloud |
| + / − | Larger / smaller points |
| O | Single / overlay mode |
| ⌘F | Search |
| ⌘R | Refresh the file list |
| ⌥⌘I / ⌥⌘P | Inspector / performance panel |
| ⌘, | Settings |
| Esc | Cancel picking or the current load |

Drag to rotate, right-drag or Shift-drag to pan, scroll to zoom and
double-click a point to make it the pivot. On a trackpad, swipe with two
fingers to rotate and pinch to zoom.

## Build from source

You need Xcode 26 or later with the Metal Toolchain
(`xcodebuild -downloadComponent MetalToolchain`), CMake 3.24 or later and
[XcodeGen](https://github.com/yonaskolb/XcodeGen)
(`brew install cmake xcodegen`). All third-party code is in the repository,
so the build needs no network.

```sh
git clone https://github.com/HyperLambdaX/PointLoom.git
cd PointLoom
xcodegen generate
xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Release -derivedDataPath build-xcode build
open build-xcode/Build/Products/Release/PointLoom.app
```

[CONTRIBUTING.md](CONTRIBUTING.md) covers the tests, packaging and the rules
for changes.

## Architecture

| Target | Language | Role |
|---|---|---|
| `PointLoomCore` | C++20 | All domain logic: workspace, camera math, loading, input semantics, scene description. No Apple SDK, no GPU API. |
| `PointLoomMetal` | C++ with [metal-cpp](https://github.com/apple/metal-cpp) | GPU memory, pipelines and drawing. |
| `PointLoomMacBridge` | Objective-C++ | Swift interop and the renderer entry point. |
| App | SwiftUI and a little AppKit | Windows, menus, input capture, text formatting. |

## License

PointLoom is released under the [MIT License](LICENSE). The app includes
[fast_float](https://github.com/fastfloat/fast_float), the
[Turbo colormap](https://gist.github.com/mikhailov-work/6a308c20e494d9e0ccc29036b28faa7a)
and [metal-cpp](https://github.com/apple/metal-cpp); their licences are under
Help ▸ Third-Party Notices. [CHANGELOG.md](CHANGELOG.md) lists what each
release contains and [SECURITY.md](SECURITY.md) how to report a vulnerability.
