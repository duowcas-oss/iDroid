#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the optional QEMU host ELF files for a local Android build."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import os
import shutil
import struct
import subprocess
import tarfile
import tempfile
from urllib.parse import quote
from urllib.request import urlopen

KIT = Path(__file__).resolve().parent
PLATFORM_LIBRARIES = {"libc.so", "libm.so", "libdl.so", "liblog.so"}
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
PROGRAM_HEADER = struct.Struct("<IIQQQQQQ")
DYNAMIC = struct.Struct("<qQ")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(package, repository, directory):
    path = directory / (package["name"] + ".deb")
    if path.exists() and digest(path) == package["sha256"]:
        return path
    url = repository + quote(package["archive"], safe="/:")
    with tempfile.NamedTemporaryFile(dir=directory, delete=False) as partial:
        tmp = Path(partial.name)
        try:
            with urlopen(url, timeout=90) as stream:
                shutil.copyfileobj(stream, partial)
            partial.flush()
            if tmp.stat().st_size != package["size"] or digest(tmp) != package["sha256"]:
                raise ValueError(f'{package["name"]}: downloaded archive differs from the lock')
            os.replace(tmp, path)
        finally:
            tmp.unlink(missing_ok=True)
    return path


def adapt_elf(original, names, own_name):
    """Rewrite only existing dependency, SONAME and search-path string slots.

    The new names fit the old slots. Program headers and all loadable segment offsets
    and sizes retain their original values, including Android large-page alignment.
    """
    data = bytearray(original)
    header = ELF_HEADER.unpack_from(data)
    ident, machine = header[0], header[2]
    if ident[:6] != b"\x7fELF\x02\x01" or machine != 183 or header[9] != PROGRAM_HEADER.size:
        raise ValueError("expected a little-endian AArch64 ELF64")
    phoff, count = header[5], header[10]
    segments = [PROGRAM_HEADER.unpack_from(data, phoff + i * header[9]) for i in range(count)]
    dynamic, = (segment for segment in segments if segment[0] == 2)
    entries = []
    for pos in range(dynamic[2], dynamic[2] + dynamic[5], DYNAMIC.size):
        tag, value = DYNAMIC.unpack_from(data, pos)
        if tag == 0:
            break
        entries.append((tag, value))
    str_address, = (value for tag, value in entries if tag == 5)
    str_size, = (value for tag, value in entries if tag == 10)
    segment, = (s for s in segments if s[0] == 1 and s[3] <= str_address
                and str_address + str_size <= s[3] + s[5])
    start = segment[2] + str_address - segment[3]
    edits = {}
    for tag, offset in entries:
        if tag not in (1, 14, 15, 29):
            continue
        position = start + offset
        end = original.index(b"\0", position, start + str_size)
        old = original[position:end].decode("ascii")
        if tag == 1:  # DT_NEEDED
            new = old if old in PLATFORM_LIBRARIES else names[old]
        elif tag == 14:  # DT_SONAME
            if old != own_name:
                raise ValueError(f"unexpected SONAME {old} for {own_name}")
            new = names[old]
        else:  # DT_RPATH or DT_RUNPATH
            new = "$ORIGIN"
        if len(new) > len(old):
            raise ValueError(f"new dynamic string does not fit: {old} -> {new}")
        edits[position] = new.encode().ljust(len(old), b"\0")
    for position, replacement in edits.items():
        data[position:position + len(replacement)] = replacement
    return data


def unpack(package, archive, names, dest):
    members = {member["member"]: member for member in package["members"]}
    with subprocess.Popen(["dpkg-deb", "--fsys-tarfile", archive], stdout=subprocess.PIPE) as tar:
        with tarfile.open(fileobj=tar.stdout, mode="r|") as files:
            for entry in files:
                key = entry.name.removeprefix("./")
                if key not in members:
                    continue
                member = members.pop(key)
                if not entry.isfile():
                    raise ValueError(f"{key} is not a regular file")
                raw = files.extractfile(entry).read()
                if hashlib.sha256(raw).hexdigest() != member["sha256"]:
                    raise ValueError(f"{key}: unexpected ELF input digest")
                payload = adapt_elf(raw, names, member["input_name"])
                if hashlib.sha256(payload).hexdigest() != member["apk_sha256"]:
                    raise ValueError(f"{key}: unexpected APK output digest")
                path = dest / member["apk_name"]
                path.write_bytes(payload)
                path.chmod(0o755)
        # Drain tar padding before waiting, including any end blocks after its logical EOF.
        while tar.stdout.read(65536):
            pass
        if tar.wait() != 0 or members:
            raise ValueError(f'{package["name"]}: missing payload or failed extraction')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", required=True, type=Path, help="reusable directory for verified .deb downloads")
    parser.add_argument("--out", required=True, type=Path, help="new host output directory")
    args = parser.parse_args()
    manifest = json.loads((KIT / "host-packages.lock.json").read_text())
    packages = manifest["packages"]
    names = {m["input_name"]: m["apk_name"] for pkg in packages for m in pkg["members"]}
    if len(names) != sum(len(pkg["members"]) for pkg in packages) or len(set(names.values())) != len(names):
        raise ValueError("duplicate input or output basename in lock")
    if args.out.exists():
        raise FileExistsError(f"{args.out} already exists")
    args.cache.mkdir(parents=True, exist_ok=True)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".softvm-host-", dir=args.out.parent) as work:
        staging = Path(work) / "host"
        staging.mkdir()
        def process(package):
            archive = download(package, manifest["repository"], args.cache)
            unpack(package, archive, names, staging)
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(process, packages))
        staging.rename(args.out)
    print(f"Verified {len(packages)} packages and assembled {len(names)} Android arm64 files in {args.out}")


if __name__ == "__main__":
    main()
