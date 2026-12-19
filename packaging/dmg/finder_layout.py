#!/usr/bin/env python3
"""Fixed Finder icon view for the PointLoom HFS+ image. Python 3 standard library.

Only layout metadata is written here. The shell script builds the TIFF with
macOS tools. This is a single-leaf writer for a fresh, dedicated disk image,
not a general .DS_Store editor. Binary layout reference:
https://metacpan.org/dist/Mac-Finder-DSStore/view/DSStoreFormat.pod
"""

import os
from pathlib import Path
import plistlib
import struct
import sys

VOLUME = "PointLoom"
PICTURE = ".background.tiff"
WIDTH, HEIGHT = 560, 324
TITLEBAR_HEIGHT = 32  # Finder's WindowBounds includes the macOS titlebar.
# Finder may honour a user's global path bar setting even with ShowPathbar
# disabled. Keep the bottom of the artwork visible in either configuration.
PATHBAR_ALLOWANCE = 28
POSITIONS = {"PointLoom.app": (128, 152), "Applications": (432, 152)}
ICON, LABEL = 128, 14
BG_RGB = (254.0 / 255.0, 251.0 / 255.0, 250.0 / 255.0)  # Matches PointLoom-background.png
MAC_EPOCH_DELTA = 2082844800  # seconds between 1904 and 1970
PAGE = 4096


def words(*numbers):
    return struct.pack(">%dI" % len(numbers), *numbers)


def alias_record(volume_birth, file_birth, file_id):
    """Version 2 HFS+ file alias. The picture is directly in the volume root."""
    vol, pic = VOLUME.encode("ascii"), PICTURE.encode("ascii")
    vd = int(volume_birth) + MAC_EPOCH_DELTA
    fd = int(file_birth) + MAC_EPOCH_DELTA
    if not 2 < file_id < 0xFFFFFFFF:
        raise ValueError("Expected the catalog ID of a file on HFS+")
    alias = bytearray(150)
    struct.pack_into(">H", alias, 6, 2)
    struct.pack_into(">28pI2s", alias, 10, vol, vd, b"H+")
    # Parent folder ID 2 is the root in HFS+. Leave type and creator unset.
    struct.pack_into(">I64pII", alias, 46, 2, pic, file_id, fd)
    struct.pack_into(">hh", alias, 130, -1, -1)

    def tag(code, payload):
        alias.extend(struct.pack(">hH", code, len(payload)))
        alias.extend(payload)
        if len(payload) % 2:
            alias.append(0)

    tag(0, vol)
    for code, stamp in ((16, vd), (17, fd)):
        tag(code, struct.pack(">Q", stamp << 16))
    tag(2, vol + b":" + pic)
    for code, name in ((14, PICTURE), (15, VOLUME)):
        tag(code, struct.pack(">H", len(name)) + name.encode("utf-16be"))
    tag(18, b"/" + pic)
    # Never record the build machine's username or temporary mount path.
    tag(19, b"/Volumes/" + vol)
    tag(-1, b"")
    struct.pack_into(">H", alias, 4, len(alias))
    return bytes(alias)


def make_store(alias):
    """Emit Finder's binary plists, view selection and two actual file positions."""
    window_height = HEIGHT + TITLEBAR_HEIGHT + PATHBAR_ALLOWANCE
    window = dict(WindowBounds="{{160, 140}, {%d, %d}}" % (WIDTH, window_height),
                  ShowStatusBar=False, ShowToolbar=False, ShowPathbar=False,
                  ShowSidebar=False, SidebarWidth=0, ContainerShowSidebar=False,
                  PreviewPaneVisibility=False, ShowTabView=False)
    view = dict(viewOptionsVersion=1, backgroundType=2, backgroundImageAlias=alias,
                backgroundColorRed=BG_RGB[0], backgroundColorGreen=BG_RGB[1], backgroundColorBlue=BG_RGB[2],
                arrangeBy="none", iconSize=float(ICON), textSize=float(LABEL),
                gridSpacing=100.0, gridOffsetX=0.0, gridOffsetY=0.0,
                scrollPositionX=0.0, scrollPositionY=0.0, labelOnBottom=True,
                showItemInfo=False, showIconPreview=True)
    records = {}

    def entry(name, code, kind, data):
        filename = name.encode("utf-16be")
        if kind == b"blob":
            data = words(len(data)) + data
        records[(name.casefold(), code)] = words(len(filename) // 2) + filename + code + kind + data

    for code, settings in ((b"bwsp", window), (b"icvp", view)):
        entry(".", code, b"blob", plistlib.dumps(settings, fmt=plistlib.FMT_BINARY))
    for code in (b"icvl", b"vstl"):
        entry(".", code, b"type", b"icnv")
    entry(".", b"vSrn", b"long", words(1))
    for name, (x, y) in POSITIONS.items():
        entry(name, b"Iloc", b"blob", words(x, y) + b"\xff" * 6 + b"\x00\x00")

    count = len(records)
    leaf = words(0, count) + b"".join(records[k] for k in sorted(records))
    if len(leaf) > PAGE:
        raise ValueError("Layout is too large for a single Finder page")

    # Buddy offsets start at file byte 4. Block 0 is the allocator at 2048,
    # block 1 the tree descriptor at 32 and block 2 the leaf at 4096.
    table = words(3, 0, 2048 | 11, 32 | 5, PAGE | 12).ljust(8 + 256 * 4, b"\0")
    table += words(1) + b"\x04DSDB" + words(1)
    for exp in range(32):
        unused = 6 <= exp <= 10 or 13 <= exp <= 30
        table += words(1, 1 << exp) if unused else words(0)
    if len(table) > 2048:
        raise ValueError("Invalid allocation table size")
    header = words(1) + b"Bud1" + words(2048, 2048, 2048) + bytes(16)
    tree = words(2, 0, count, 1, PAGE)
    return ((header + tree).ljust(2052, b"\0") + table.ljust(2048, b"\0")
            + leaf.ljust(PAGE, b"\0"))


def on_volume(mode, volume):
    picture = volume / PICTURE
    if not os.path.ismount(volume) or not picture.is_file() or picture.is_symlink():
        raise SystemExit("A mounted image with a real .background.tiff is required")
    root, art = volume.stat(), picture.stat()
    if root.st_ino != 2 or art.st_dev != root.st_dev:
        raise SystemExit("Unexpected volume or picture location. Use the HFS+ build script.")
    store = volume / ".DS_Store"
    data = make_store(alias_record(root.st_birthtime, art.st_birthtime, art.st_ino))
    if mode == "write":
        with store.open("xb") as output:
            output.write(data)
    if store.is_symlink() or store.read_bytes() != data:
        raise SystemExit("Finder layout or HFS+ alias did not survive packaging")


if __name__ == "__main__":
    if sys.argv[1:] == ["size"]:
        print(WIDTH, HEIGHT)
    elif sys.argv[1:] == ["volume"]:
        print(VOLUME)
    elif len(sys.argv) == 3 and sys.argv[1] in ("write", "verify"):
        on_volume(sys.argv[1], Path(sys.argv[2]))
    else:
        raise SystemExit("Usage: finder_layout.py size | volume | {write,verify} MOUNT_POINT")
