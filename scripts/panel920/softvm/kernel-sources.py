#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collect the exact Alpine Linux kernel source inputs and APKBUILD into a tar."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import tarfile
import tempfile
import urllib.request

APORTS = "https://raw.githubusercontent.com/alpinelinux/aports/dd94d896d312c363b34d0f13970fde25def57bb1/main/linux-lts/"
LINUX = "https://cdn.kernel.org/pub/linux/kernel/v6.x/"


def download(url, path, hash_type, expected):
    hasher = hash_type()
    with urllib.request.urlopen(url, timeout=120) as src, path.open("wb") as dst:
        for chunk in iter(lambda: src.read(1024 * 1024), b""):
            hasher.update(chunk)
            dst.write(chunk)
    if hasher.hexdigest() != expected:
        raise ValueError("source digest differs for " + path.name)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("archive", type=Path)
    dest = p.parse_args().archive
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as workdir:
        work = Path(workdir)
        recipe = work / "APKBUILD"
        download(APORTS + "APKBUILD", recipe, hashlib.sha256,
                 "8184137c689c523a776ca19f880abd859a18ef4b6873f32606c7cb715c88d5c4")
        matches = re.findall(r"^([a-f0-9]{128})  ([A-Za-z0-9_.-]+)$", recipe.read_text(), re.M)
        entries = dict((name, digest) for digest, name in matches)
        if not {"linux-6.12.tar.xz", "patch-6.12.115.patch.xz", "virt.aarch64.config"} <= entries.keys():
            raise ValueError("missing pinned Alpine sources")
        with tarfile.open(work / "sources.tar", "w") as archive:
            archive.add(recipe, arcname="linux-lts/APKBUILD")
            for name, digest in entries.items():
                url = APORTS + name
                if name == "linux-6.12.tar.xz":
                    url = LINUX + name
                elif name == "patch-6.12.115.patch.xz":
                    url = LINUX + "patch-6.12.115.xz"
                src = work / name
                download(url, src, hashlib.sha512, digest)
                archive.add(src, arcname="linux-lts/" + name)
                src.unlink()
        os.replace(work / "sources.tar", dest)


if __name__ == "__main__":
    main()
