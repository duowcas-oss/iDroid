#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the two ARM Linux guest assets for the Panel 920 software CPU backend."""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tempfile
import urllib.request

HERE = Path(__file__).resolve().parent
RELEASE = "https://dl-cdn.alpinelinux.org/alpine/v3.22/releases/aarch64/netboot-3.22.8/"
KERNEL = "6.12.115-0-virt"
INPUTS = {
    "vmlinuz-virt": "ebf299aa6829b15166008db24b076ac0a8b3e778c72ed66be488742aaf05d741",
    "modloop-virt": "fb554a7704d5abbb7a8f2dcd8d6b09f67ceaef86a1ffa5576a9dc6a1a65ec320",
}
MODULES = (
    "drivers/virtio/virtio_mmio", "fs/netfs/netfs", "net/9p/9pnet",
    "net/9p/9pnet_virtio", "fs/9p/9p", "net/core/failover",
    "drivers/net/net_failover", "drivers/net/virtio_net",
)


def digest(path):
    with path.open("rb") as src:
        total = hashlib.sha256()
        for chunk in iter(lambda: src.read(1024 * 1024), b""):
            total.update(chunk)
        return total.hexdigest()


def is_static_aarch64(data):
    if len(data) < 64 or data[:6] != b"\x7fELF\x02\x01":
        return False
    kind, machine, _, entry, phoff = struct.unpack_from("<HHIQQ", data, 16)
    phentsize, phnum = struct.unpack_from("<HH", data, 54)
    if kind not in (2, 3) or machine != 183 or not entry or phentsize != 56 or phoff + phnum * phentsize > len(data):
        return False
    headers = [struct.unpack_from("<I", data, phoff + i * phentsize)[0] for i in range(phnum)]
    return 1 in headers and 3 not in headers  # PT_LOAD and no PT_INTERP


def fetch(cache, name):
    target = cache / name
    if not target.exists():
        with tempfile.NamedTemporaryFile(dir=cache, delete=False) as download:
            temp = Path(download.name)
        try:
            with urllib.request.urlopen(RELEASE + name, timeout=90) as src, temp.open("wb") as dst:
                shutil.copyfileobj(src, dst)
            if digest(temp) != INPUTS[name]:
                raise ValueError("Alpine SHA-256 differs for " + name)
            os.replace(temp, target)
        finally:
            temp.unlink(missing_ok=True)
    if digest(target) != INPUTS[name]:
        raise ValueError("Alpine SHA-256 differs for cached " + str(target))
    return target


def write_initrd(target, files):
    # SVR4 newc. Stable inodes, owners and timestamps make the archive reproducible.
    output = bytearray()
    for inode, (name, mode, content, major, minor) in enumerate(files, 1):
        encoded = name.encode("ascii") + b"\0"
        header = (inode, mode, 0, 0, 1, 0, len(content), 0, 0, major, minor, len(encoded), 0)
        output.extend(b"070701" + b"".join(f"{field:08x}".encode() for field in header) + encoded)
        output.extend(bytes(-len(output) % 4))
        output.extend(content)
        output.extend(bytes(-len(output) % 4))
    with target.open("wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=0) as dst:
        dst.write(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ikernel", required=True, type=Path, help="built static ARM64 ikernel from this source tree")
    parser.add_argument("--ndk", required=True, type=Path, help="Android NDK r29")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--cache", type=Path, help="verified Alpine download cache")
    parser.add_argument("--unsquashfs", default="unsquashfs")
    args = parser.parse_args()
    if "Pkg.Revision = 29." not in (args.ndk / "source.properties").read_text():
        parser.error("--ndk must point at Android NDK r29")
    clang, = (args.ndk / "toolchains/llvm/prebuilt").glob("*/bin/aarch64-linux-android30-clang")
    ikernel = args.ikernel.read_bytes()
    if not is_static_aarch64(ikernel):
        parser.error("--ikernel must be a standalone little-endian AArch64 executable")
    args.out.mkdir(parents=True, exist_ok=True)
    cache = args.cache or args.out.parent / "alpine-3.22.8"
    cache.mkdir(parents=True, exist_ok=True)
    wrapper = fetch(cache, "vmlinuz-virt").read_bytes()
    modloop = fetch(cache, "modloop-virt")
    if wrapper[4:8] != b"zimg" or wrapper[24:28] != b"gzip":
        raise ValueError("unexpected arm64 EFI zboot wrapper")
    start, length = struct.unpack_from("<II", wrapper, 8)
    image = gzip.decompress(wrapper[start:start + length])
    if image[56:60] != b"ARM\x64":
        raise ValueError("not a raw Linux arm64 Image")
    with tempfile.TemporaryDirectory(dir=args.out) as work:
        work = Path(work)
        (work / "linux").write_bytes(image)
        subprocess.run([clang, "-std=gnu11", "-O2", "-g0", "-Wall", "-Wextra", "-Werror",
                        "-static", "-s", HERE / "init.c", "-o", work / "init"], check=True)
        files = [(d, stat.S_IFDIR | 0o755, b"", 0, 0)
                 for d in ("dev", "etc", "proc", "sys", "panel", "panel/root", "panel/disks", "panel/state", "licenses")]
        files.extend([("dev/console", stat.S_IFCHR | 0o600, b"", 5, 1),
                      ("dev/null", stat.S_IFCHR | 0o666, b"", 1, 3),
                      ("init", stat.S_IFREG | 0o755, (work / "init").read_bytes(), 0, 0),
                      ("ikernel", stat.S_IFREG | 0o755, ikernel, 0, 0),
                      ("etc/resolv.conf", stat.S_IFREG | 0o644, b"nameserver 10.0.2.3\n", 0, 0)])
        for name in MODULES:
            path = f"modules/{KERNEL}/kernel/{name}.ko"
            body = subprocess.check_output([args.unsquashfs, "-cat", modloop, path])
            if not body.startswith(b"\x7fELF") or ("vermagic=" + KERNEL).encode() not in body:
                raise ValueError("wrong or missing Linux kernel module: " + path)
            files.append((name.split("/")[-1] + ".ko", stat.S_IFREG | 0o644, body, 0, 0))
        linux_notices = [HERE / "licenses" / name for name in ("GPL-2.0", "Linux-COPYING", "Linux-syscall-note")]
        for license_file in [HERE / "GUEST-SOURCES.md", *linux_notices, args.ndk / "NOTICE", args.ndk / "NOTICE.toolchain"]:
            files.append(("licenses/" + license_file.name, stat.S_IFREG | 0o644, license_file.read_bytes(), 0, 0))
        files.append(("TRAILER!!!", 0, b"", 0, 0))
        write_initrd(work / "initrd.gz", files)
        assets = ("linux", "initrd.gz")
        sums = "".join(f"{digest(work / name)}  {name}\n" for name in assets)
        (work / "SHA256SUMS").write_text(sums, encoding="ascii")
        for name in (*assets, "SHA256SUMS"):
            (work / name).replace(args.out / name)
        print(sums, end="")


if __name__ == "__main__":
    main()
