# /// script
# requires-python = "==3.12.*"
# dependencies = [
#     "laspy==2.7.0",
#     "pyproj==3.8.0",
#     "numpy==2.5.5",
# ]
# ///
"""Writes the laspy fixtures in Core/tests/fixtures/las/.

One-off tool, not part of the build and not run in CI (see
Core/tests/fixtures/README.md). Run with uv, which installs the pinned
versions into an isolated environment:

    uv run Core/tests/fixtures/gen/laspy/gen_laspy_fixtures.py Core/tests/fixtures/las

Values follow the formulas in Core/tests/fixtures/README.md (section "LAS")
and Core/tests/test_las_fixtures.cpp; keep the three in sync.
"""

import pathlib
import sys

import laspy
import numpy as np
import pyproj

N = 40

# name, version, point format, CRS (EPSG or None), 8-bit colours, extra dims
CLOUDS = [
    ("pf0_v12", "1.2", 0, None, False, False),
    ("pf1_v12_utm", "1.2", 1, "EPSG:32650", False, False),
    ("pf2_v12_rgb8", "1.2", 2, None, True, False),
    ("pf3_v12_rgb16_ftus", "1.2", 3, "EPSG:2227", False, False),
    ("pf4_v13", "1.3", 4, None, False, False),
    ("pf5_v13_utm", "1.3", 5, "EPSG:32650", False, False),
    ("pf6_v14_utm", "1.4", 6, "EPSG:32650", False, False),
    ("pf7_v14_ftus", "1.4", 7, "EPSG:2227", False, False),
    ("pf8_v14_geographic", "1.4", 8, "EPSG:4326", False, False),
    ("pf9_v14", "1.4", 9, None, False, False),
    ("pf10_v14_compound", "1.4", 10, "EPSG:6339+6360", False, False),
    ("pf6_v14_extra", "1.4", 6, None, False, True),
]


def write(out_dir: pathlib.Path, name, version, point_format, epsg, rgb8, extra):
    i = np.arange(N, dtype=np.int64)
    geographic = epsg == "EPSG:4326"
    header = laspy.LasHeader(point_format=point_format, version=version)
    header.scales = np.array([1e-7, 1e-7, 0.01] if geographic else [0.01, 0.01, 0.01])
    header.offsets = np.array([117.0, 31.0, 0.0] if geographic else [500000.0, 3500000.0, 50.0])
    header.system_identifier = "PointLoom fixtures"
    header.generating_software = f"laspy {laspy.__version__}"
    if extra:
        header.add_extra_dims([
            laspy.ExtraBytesParams(name="height above ground", type=np.uint16),
            laspy.ExtraBytesParams(name="range", type=np.float64),
        ])
    if epsg is not None:
        header.add_crs(pyproj.CRS.from_user_input(epsg))

    las = laspy.LasData(header)
    las.X = (i % 64) * 25
    las.Y = ((i // 64) % 64) * 50
    las.Z = (i % 16) * 12 - 100
    las.intensity = (977 * i) % 65536
    if point_format < 6:
        las.classification = i % 32
    else:
        las.classification = (11 * i) % 256
    las.withheld = (i % 4) == 1
    las.return_number = np.ones(N, dtype=np.uint8)
    las.number_of_returns = np.ones(N, dtype=np.uint8)
    if "gps_time" in las.point_format.dimension_names:
        las.gps_time = 1.5 * i
    if "red" in las.point_format.dimension_names:
        if rgb8:
            las.red, las.green, las.blue = (37 * i + 11) % 256, (91 * i + 7) % 256, (13 * i + 3) % 256
        else:
            las.red, las.green, las.blue = (997 * i + 300) % 65536, (6151 * i + 7) % 65536, (389 * i + 4096) % 65536
    if extra:
        las["height above ground"] = (3 * i) % 65536
        las["range"] = 0.5 * i
    path = out_dir / f"{name}.las"
    las.write(path)
    print(f"wrote {path}")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    out_dir = pathlib.Path(sys.argv[1])
    out_dir.mkdir(parents=True, exist_ok=True)
    for cloud in CLOUDS:
        write(out_dir, *cloud)
    print(f"laspy {laspy.__version__}, pyproj {pyproj.__version__} (PROJ {pyproj.proj_version_str}), numpy {np.__version__}")


if __name__ == "__main__":
    main()
