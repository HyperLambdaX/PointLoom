# Changelog

Notable changes to PointLoom are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the versions
follow [Semantic Versioning](https://semver.org/).

## [0.1.0] - Unreleased

The first public release.

### Added

- Reads PCD (ascii, binary, binary_compressed) and LAS 1.2–1.4 with point
  formats 0–10. The coordinate system and units of a file are shown and never
  reprojected.
- Opens a folder, searched recursively, or a single file. ↑/↓ switch files,
  neighbouring files are prefetched and recently viewed ones are cached
  within a memory budget. The list refreshes when files are added, removed or
  rewritten.
- Keeps world coordinates in double precision and renders every cloud
  relative to the camera, so clouds at UTM-scale coordinates do not jitter.
- Orbit, pan and zoom around a pivot that can be picked on a point; Trackball
  and Turntable rotation.
- Overlay mode shows several clouds at once, for example an algorithm's
  output on its source scan, with files and folders added by drag and drop.
- Colours by height, intensity, RGB, label and cloud, optional Eye-Dome
  Lighting, and dark and light canvases.
- An inspector with the file's fields, header, coordinate system, load
  timings and the full-precision coordinates of a picked point, and a
  performance panel.

### Known limitations

- The app is signed ad hoc and not notarized by Apple. macOS blocks the first
  launch of each version until you allow it; the README describes how.
- Apple Silicon only, macOS 15 or later.
- LAZ files are listed but not read.
- Switching quickly between cached clouds of several million points can take
  longer than 50 ms per switch.

### Not yet verified

- macOS 15 beyond starting the app and opening a point cloud, which each
  release is checked for automatically. Development and manual testing happen
  on macOS 27, the automated tests run on macOS 26.
- Files on external and network volumes, and moving the window between
  displays.
- Load times with a cold file cache.
- Rotating and panning with a mouse; the gestures were tested on a trackpad.
- Picked coordinates of real LAS files against the software that exported
  them. The reader is checked against files written by PCL, Open3D and laspy.
