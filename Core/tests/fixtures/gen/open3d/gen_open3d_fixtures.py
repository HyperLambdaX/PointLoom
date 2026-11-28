# /// script
# requires-python = "==3.12.*"
# dependencies = [
#     "open3d==0.19.0",
#     "numpy==2.5.5",
# ]
# ///
"""Writes the Open3D fixtures in Core/tests/fixtures/open3d/.

One-off tool, not part of the build and not run in CI (see
Core/tests/fixtures/README.md). Run with uv, which installs the pinned
versions into an isolated environment:

    uv run Core/tests/fixtures/gen/open3d/gen_open3d_fixtures.py Core/tests/fixtures/open3d

Values follow the formulas in Core/tests/fixtures/README.md (and
Core/tests/support/ReferenceCloud.hpp); keep the three in sync.
"""

import pathlib
import sys

import numpy as np
import open3d as o3d

FORMATS = [
    ("ascii", dict(write_ascii=True, compressed=False)),
    ("binary", dict(write_ascii=False, compressed=False)),
    ("binary_compressed", dict(write_ascii=False, compressed=True)),
]


def ref_xyz(n, base=(0.0, 0.0, 0.0), invalid=False):
    i = np.arange(n, dtype=np.int64)
    xyz = np.stack(
        [
            base[0] + 0.25 * (i % 64),
            base[1] + 0.5 * ((i // 64) % 64),
            base[2] + 0.125 * (i % 16) - 1.0,
        ],
        axis=1,
    ).astype(np.float64)
    if invalid:
        # Records 3, 13, ... x = NaN; 6, 16, ... y = +Inf; 8, 18, ... z = -Inf.
        xyz[i % 10 == 3, 0] = np.nan
        xyz[i % 10 == 6, 1] = np.inf
        xyz[i % 10 == 8, 2] = -np.inf
    return xyz


def ref_rgb(n):
    i = np.arange(n, dtype=np.int64)
    return np.stack([(i * 37 + 11) % 256, (i * 91 + 7) % 256, (i * 13 + 3) % 256], axis=1)


def ref_intensity(n):
    return (np.arange(n, dtype=np.int64) * 7) % 251


def ref_label(n):
    return np.arange(n, dtype=np.int64) % 7


def ref_normal(n):
    i = np.arange(n, dtype=np.int64)
    return np.stack([np.full(n, 0.5), np.full(n, -0.25), 0.125 * (i % 8)], axis=1)


def write_legacy(out, name, pcd):
    for fmt, kwargs in FORMATS:
        path = out / f"{name}_{fmt}.pcd"
        if not o3d.io.write_point_cloud(str(path), pcd, **kwargs):
            sys.exit(f"failed to write {path}")
        print(f"wrote {path}")


def write_tensor(out, name, pcd):
    for fmt, kwargs in FORMATS:
        path = out / f"{name}_{fmt}.pcd"
        if not o3d.t.io.write_point_cloud(str(path), pcd, **kwargs):
            sys.exit(f"failed to write {path}")
        print(f"wrote {path}")


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: gen_open3d_fixtures.py <output-dir>")
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    n = 40

    # Legacy API: points (stored as float32 by the writer), colours in [0, 1]
    # (packed into a float "rgb"), normals.
    pcd = o3d.geometry.PointCloud()
    pcd.points = o3d.utility.Vector3dVector(ref_xyz(n))
    pcd.colors = o3d.utility.Vector3dVector(ref_rgb(n) / 255.0)
    pcd.normals = o3d.utility.Vector3dVector(ref_normal(n))
    write_legacy(out, "legacy_xyz_rgb_normal", pcd)

    # Legacy API with invalid points.
    pcd = o3d.geometry.PointCloud()
    pcd.points = o3d.utility.Vector3dVector(ref_xyz(n, invalid=True))
    write_legacy(out, "legacy_xyz_invalid", pcd)

    # Tensor API: float64 positions at UTM scale, float32 intensity, int32
    # label, colours.
    t = o3d.t.geometry.PointCloud()
    t.point.positions = o3d.core.Tensor(ref_xyz(n, base=(500000.0, 3500000.0, 50.0), invalid=True), o3d.core.float64)
    t.point.intensity = o3d.core.Tensor(ref_intensity(n).astype(np.float32)[:, None])
    t.point.label = o3d.core.Tensor(ref_label(n).astype(np.int32)[:, None])
    t.point.colors = o3d.core.Tensor((ref_rgb(n) / 255.0).astype(np.float32))
    write_tensor(out, "tensor_f8_utm", t)

    # Tensor API: float32 positions and attribute types the viewer only lists.
    t = o3d.t.geometry.PointCloud()
    t.point.positions = o3d.core.Tensor(ref_xyz(n).astype(np.float32))
    t.point.intensity = o3d.core.Tensor(ref_intensity(n).astype(np.uint16)[:, None])
    t.point.ring = o3d.core.Tensor((np.arange(n) % 32).astype(np.uint8)[:, None])
    t.point.timestamp = o3d.core.Tensor((1700000000.0 + 0.5 * np.arange(n))[:, None])
    write_tensor(out, "tensor_f4_extra", t)


if __name__ == "__main__":
    main()
