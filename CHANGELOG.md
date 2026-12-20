# Changelog

Notable changes to PointLoom are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the versions
follow [Semantic Versioning](https://semver.org/).

## [0.1.0] - 2026-12-20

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
- Orbit, pan and zoom around a pivot you can pick on a point. Choose between
  Trackball and Turntable rotation and adjust the rotation sensitivity.
- Overlay mode shows several clouds at once, for example an algorithm's
  output on its source scan. Drag a folder onto the viewport to overlay it
  or onto the sidebar to add it without changing the view. Refreshing during
  a scan preserves the active cloud and the view.
- Colours by height, intensity, RGB, label and cloud, optional Eye-Dome
  Lighting, and dark and light canvases.
- The inspector shows file metadata, load timings and the coordinates and
  source attributes of a picked point. When you pick points in quick
  succession, the last pick takes precedence, even in a large compressed PCD.
- The performance panel shows point counts and memory usage. Overlay mode
  can sample large clouds to fit more layers within the memory budget.

### Known limitations

- The app is signed ad hoc and has not been notarized by Apple. macOS may
  block the first launch. See the [installation instructions](https://github.com/HyperLambdaX/PointLoom#install).
- The memory budget covers point cloud data. Total process memory can be
  higher. If the source record does not fit, the inspector reports the picked
  coordinates at display precision only.
- Apple Silicon only, macOS 15 or later.
- LAZ files are listed but not read.
- Switching quickly between cached clouds of several million points can take
  longer than 50 ms per switch.

### Not yet verified

- Full use on macOS 15. The automated check covers launching the app and
  opening a sample point cloud. Most testing takes place on macOS 26 and 27.
- Files on external and network volumes, and moving the window between
  displays.
- Load times with a cold file cache.
- Rotating and panning with a mouse. We tested these gestures on a trackpad.
- Picked coordinates of real LAS files against the software that exported
  them. The reader is checked against files written by PCL, Open3D and laspy.
