<p align="center">
  <img src="App/Assets.xcassets/AppIcon.appiconset/icon_256x256.png" width="128" height="128" alt="PointLoom app icon">
</p>

<h1 align="center">PointLoom</h1>

<p align="center">
  <strong>Browse fast. Overlay to compare. Stay precise.</strong><br>
  A lightweight, high-performance point cloud viewer for macOS.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/macOS-15%2B-000000?style=flat-square" alt="macOS 15 or later">
  <img src="https://img.shields.io/badge/Apple%20Silicon-arm64-000000?style=flat-square" alt="Apple Silicon, arm64">
  <img src="https://img.shields.io/badge/formats-PCD%20%7C%20LAS-000000?style=flat-square" alt="Reads PCD and LAS">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-4c9aff?style=flat-square" alt="MIT License"></a>
</p>

<p align="center">
  <a href="https://github.com/HyperLambdaX/PointLoom/releases/latest"><strong>Download</strong></a>
  &nbsp;·&nbsp;
  <a href="#build-from-source"><strong>Build from source</strong></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/HyperLambdaX/PointLoom/issues/new/choose"><strong>Report an issue</strong></a>
</p>

<p align="center">
  <img src="docs/images/pointloom-dark.png" alt="A suspension bridge point cloud coloured by height on the dark canvas">
</p>

Open a folder and flip through point clouds with ↑/↓ like photos in Finder,
overlay an algorithm's output on the raw scan to compare them, and orbit the
cloud you are looking at, even when clouds sit kilometres apart at UTM-scale
coordinates.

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
- **Inspector**: view fields, the file header, coordinate system and load
  timings. Pick a point to see its coordinates and source attributes. If the
  source record cannot be read, the inspector labels the coordinates as
  display precision only.

<p align="center">
  <img src="docs/images/pointloom-light.png" alt="A city point cloud in RGB on the light canvas with the inspector open">
</p>

## Install

PointLoom requires **Apple Silicon and macOS 15 or later**. Most testing
takes place on macOS 26 and 27. On macOS 15, we have only verified that the
app launches and opens a sample point cloud.

### Download and verify

Download the disk image and its checksum from
[GitHub Releases](https://github.com/HyperLambdaX/PointLoom/releases) into
the same folder. For version 0.1.0, look for these two files.

- `PointLoom-0.1.0-macOS-arm64.dmg`
- `PointLoom-0.1.0-macOS-arm64.dmg.sha256`

Before opening the disk image, run this command in that folder and check
that it reports `OK`.

```sh
shasum -a 256 -c PointLoom-0.1.0-macOS-arm64.dmg.sha256
```

You can also use the [GitHub CLI](https://cli.github.com) to verify that
this repository's GitHub Actions workflow built the disk image.

```sh
gh attestation verify PointLoom-0.1.0-macOS-arm64.dmg -R HyperLambdaX/PointLoom
```

If verification fails, stop and download the files again from GitHub Releases.

### First launch

PointLoom is signed ad hoc and has not been notarized by Apple. macOS may
block the first launch. Only open the app if you trust its source.

1. Open the verified disk image and drag **PointLoom** to **Applications**.
   Wait for the copy to finish, then eject the disk image.
2. Double-click **PointLoom** in **Applications**.
3. If macOS blocks it, click **Done**. In **System Settings ▸ Privacy &
   Security**, scroll down to **Security** and click **Open Anyway** next
   to PointLoom. Confirm and authenticate if prompted. The button is
   available for about an hour after the blocked launch.

<details>
<summary>Terminal alternative for a verified download</summary>

After step 1 and before opening PointLoom, you can remove the download
quarantine flag from this copy of the app. Only do this if you have verified
the disk image and trust the download.

```sh
xattr -dr com.apple.quarantine /Applications/PointLoom.app
```

Then double-click **PointLoom** in **Applications**.

</details>

### Uninstall

Quit PointLoom and move it to the Trash. To also remove its settings, run
`defaults delete io.github.hyperlambdax.pointloom`.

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
