#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a firmware-free root for checking an expected early SIGTRAP on arm64."""
from pathlib import Path
from struct import pack_into
import argparse


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="create this new temporary directory")
    args = parser.parse_args()
    args.root.mkdir()
    cache = args.root / "System/Library/Caches/com.apple.dyld"
    cache.mkdir(parents=True)
    dylinker = args.root / "usr/lib/dyld"
    dylinker.parent.mkdir(parents=True)
    # Synthetic one-mapping dyld cache with empty image table (same header
    # offsets as tests/host/pacgacachetest.cpp). No real-library contents.
    page = 0x4000
    image = bytearray(page)
    pack_into("<16sII", image, 0, b"dyld_v1  arm64e", 0x300, 1)
    pack_into("<QQ", image, 0xe0, 0x180000000, page)
    pack_into("<QQQII", image, 0x300, 0x180000000, page, 0, 5, 5)
    (cache / "dyld_shared_cache_arm64e").write_bytes(image)
    for kind, addr, dest in ((2, 0x100000000, args.root / "fixture"), (7, 0, dylinker)):
        image = bytearray(page)
        dyld = kind == 7
        pack_into("<8I", image, 0, 0xfeedfacf, 0x0100000c, 0, kind, 2 if dyld else 1,
                  72 + (288 if dyld else 0), 0, 0)
        pack_into("<II16s4Q4I", image, 32, 0x19, 72, b"__TEXT", addr, page, 0, page, 5, 5, 0, 0)
        if dyld:
            pack_into("<4I", image, 104, 5, 288, 6, 68)
            pack_into("<Q", image, 104 + 16 + 32 * 8, 0x400)
            # BL next; STP fp,lr,[sp,#-16]!; MOV fp,sp; BRK #0x123.
            # The crash reporter should resolve both the call and the trap in dyld.
            pack_into("<4I", image, 0x400, 0x94000001, 0xa9bf7bfd, 0x910003fd, 0xd4202460)
        dest.write_bytes(image)


if __name__ == "__main__":
    main()
