# Test fixtures

Small PCD and LAS files written by independent implementations, so the reader is not
only checked against PointLoom's own test writer (which shares the reader's
assumptions). `Core/tests/test_pcd_fixtures.cpp` decodes every file and
compares it with the formulas below.

PCL, Open3D and laspy are optional, one-off generators, **not** PointLoom
dependencies: a normal build and the tests do not need them. The generator
sources live in `gen/`, are not part of the main CMake build and do not run in
CI. Only their output is committed.

| Directory | Written by | Version | Files |
|---|---|---|---|
| `pcl/` | PCL `pcl::PCDWriter` (`writeASCII` with precision 12, `writeBinary`, `writeBinaryCompressed`) | PCL 1.15.1 (Homebrew `pcl 1.15.1_8`), Apple clang 21.0.0, macOS 27.2.1 arm64 | 9 clouds x 3 formats |
| `open3d/` | Open3D `o3d.io.write_point_cloud` (legacy) and `o3d.t.io.write_point_cloud` (tensor) | open3d 0.19.0, numpy 2.5.5, CPython 3.12 (via uv 0.13.10) | 4 clouds x 3 formats |
| `las/` | laspy `LasData.write`, coordinate systems with `LasHeader.add_crs` | laspy 2.7.0, pyproj 3.8.0 (PROJ 9.8.1), numpy 2.5.5, CPython 3.12 (via uv 0.13.10) | 12 clouds (`Core/tests/test_las_fixtures.cpp`) |

## Regenerating

From the repository root:

```sh
# PCL (needs PCL with the common and io components, e.g. `brew install pcl`)
cmake -S Core/tests/fixtures/gen/pcl -B build-fixtures-pcl -DCMAKE_BUILD_TYPE=Release
cmake --build build-fixtures-pcl
build-fixtures-pcl/gen_pcl_fixtures Core/tests/fixtures/pcl

# Open3D (uv installs the versions pinned in the script's PEP 723 header
# into an isolated environment; nothing is installed globally)
uv run Core/tests/fixtures/gen/open3d/gen_open3d_fixtures.py Core/tests/fixtures/open3d

# laspy (same; pyproj writes the coordinate systems)
uv run Core/tests/fixtures/gen/laspy/gen_laspy_fixtures.py Core/tests/fixtures/las
```

## Reference values

Record index `i` (file order). Every value is exactly representable in
float32, so decoded values are compared exactly.

| Field | Value |
|---|---|
| `x` | `base.x + 0.25 * (i % 64)` |
| `y` | `base.y + 0.5 * ((i / 64) % 64)` |
| `z` | `base.z + 0.125 * (i % 16) - 1` |
| `intensity` | `(7 * i) % 251` |
| `r`, `g`, `b` | `(37 * i + 11) % 256`, `(91 * i + 7) % 256`, `(13 * i + 3) % 256` |
| alpha (`rgba` only) | `(5 * i) % 256` |
| `rgb` (PCL) | `0xFF000000 | r << 16 | g << 8 | b`, the bit pattern of a float (alpha 255, like PCL's PointXYZRGB, so many values are NaN patterns) |
| `label` | `i % 7` |
| `normal` (COUNT 3) | `0.5, -0.25, 0.125 * (i % 8)` |
| `curvature` | `0.0625 * (i % 4)` |
| `cluster_id`, `ring` | `i % 5`, `i % 32` |
| `timestamp` | `1700000000 + 0.5 * i` |

`base` is `(0, 0, 0)` except for the UTM-scale clouds (`xyz_f8_utm_organized`,
`tensor_f8_utm`), where it is `(500000, 3500000, 50)`. Clouds marked "invalid"
below have `x = NaN` for `i % 10 == 3`, `y = +Inf` for `i % 10 == 6` and
`z = -Inf` for `i % 10 == 8`.

## Clouds

PCL (`pcl/<name>_{ascii,binary,binary_compressed}.pcd`, 40 points unless noted):

| Name | Layout |
|---|---|
| `xyz` | x y z F4 |
| `xyzi_padded` | PointXYZI's memory layout (point step 32): x y z, 4 bytes gap, intensity F4, 12 bytes gap; invalid points |
| `xyzrgb_padded` | PointXYZRGB's layout: x y z, gap, rgb packed in F4, gap |
| `xyz_rgba_label` | x y z F4, rgba U4, label U4 |
| `normal_count3` | x y z F4, normal F4 COUNT 3, curvature F4, intensity U2 |
| `xyz_f8_utm_organized` | 8 x 5 organized, x y z F8 at UTM scale, intensity U1, invalid points, VIEWPOINT 10 20 30 0 0 0 1 |
| `extra_fields` | x y z F4, cluster_id U4, ring U2, label U2, timestamp F8 |
| `xyz_r_g_b` | x y z F4, r g b U1 |
| `empty` | x y z F4, no points |

What these files show about PCL 1.15:

- `writeBinary` turns gaps between fields into `_` fields (`SIZE 1`, `TYPE U`,
  `COUNT` = gap bytes) that are part of every record.
- `writeBinaryCompressed` leaves `_` fields out of both the header and the
  compressed data; each remaining field is one block of `N x SIZE x COUNT`
  bytes, in header order.
- `writeASCII` leaves `_` fields out as well, and writes a float `rgb` field
  as `TYPE U` with its uint32 bit pattern.
- `writeBinary` and `writeBinaryCompressed` extend the file to the page size
  (16 KB on Apple Silicon), so there are zero bytes after the data. Page sizes
  differ between systems, so the reader accepts any number of bytes after the
  data without a warning; `test_pcd_decode.cpp` also checks lengths that are
  not multiples of 16 KB.

Open3D (`open3d/<name>_{ascii,binary,binary_compressed}.pcd`, 40 points):

| Name | Written with |
|---|---|
| `legacy_xyz_rgb_normal` | legacy API: points (written as F4), colours `rgb / 255` (written as a packed float `rgb`; ASCII prints the float), normals (`normal_x` ...) |
| `legacy_xyz_invalid` | legacy API: points only, invalid points |
| `tensor_f8_utm` | tensor API: float64 positions at UTM scale (F8), float32 intensity, int32 label (I4), colours; invalid points |
| `tensor_f4_extra` | tensor API: float32 positions, uint16 intensity, uint8 ring, float64 timestamp |

Open3D's ASCII writer prints 10 significant digits, so `timestamp` loses its
fraction in `tensor_f4_extra_ascii.pcd`; the test expects the rounded value.

## LAS

`las/<name>.las`, 40 points each, one per point format 0-10 in the lowest LAS
version that defines it (and LAS 1.4 for 6-10), plus one with extra bytes.
Record index `i` (file order); raw integers, world = raw * scale + offset:

| Field | Value |
|---|---|
| `X`, `Y`, `Z` (raw) | `25 * (i % 64)`, `50 * ((i / 64) % 64)`, `12 * (i % 16) - 100` |
| scale, offset | `0.01` and `(500000, 3500000, 50)`; geographic: `(1e-7, 1e-7, 0.01)` and `(117, 31, 0)` |
| `intensity` | `(977 * i) % 65536` |
| `classification` | formats 0-5: `i % 32`; 6-10: `(11 * i) % 256` |
| withheld flag | `i % 4 == 1` (10 points) |
| `gps_time` | `1.5 * i` |
| `red`, `green`, `blue` (16-bit) | `(997 * i + 300) % 65536`, `(6151 * i + 7) % 65536`, `(389 * i + 4096) % 65536` |
| same, 8-bit file (`pf2_v12_rgb8`) | the PCD formulas `(37 * i + 11) % 256`, `(91 * i + 7) % 256`, `(13 * i + 3) % 256` |
| extra dims (`pf6_v14_extra`) | `height above ground` (uint16) `(3 * i) % 65536`, `range` (float64) `0.5 * i` |

Coordinate systems, as laspy writes them: LAS 1.2 / 1.3 get GeoTIFF keys with
the projected EPSG code and a citation but **no linear unit key**
(`pf1_v12_utm`: EPSG:32650, `pf3_v12_rgb16_ftus`: EPSG:2227 in US survey
feet, `pf5_v13_utm`), so PointLoom reports the unit as not specified (it
does not resolve EPSG codes, SPEC 8.1). LAS 1.4 gets a WKT 2 record and the
global encoding's WKT bit: `pf6_v14_utm` (EPSG:32650, metres), `pf7_v14_ftus`
(EPSG:2227, US survey feet), `pf8_v14_geographic` (EPSG:4326, degrees) and
`pf10_v14_compound` (EPSG:6339 + 6360: metres horizontally, US survey feet
vertically).
