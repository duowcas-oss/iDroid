#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collect the upstream source, Android patches, license notices and host assembly instructions."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import tarfile
import tempfile
from urllib.error import URLError
from urllib.request import urlopen

KIT = Path(__file__).resolve().parent
DOCUMENTS = (
    "HOST-NOTICES.md", "host-packages.lock.json", "host-sources.lock.json",
    "licenses/HOST-LICENSES.txt.gz", "build-host.py", "collect-host-sources.py",
)


def valid(path, entry):
    if not path.is_file() or path.stat().st_size != entry["size"]:
        return False
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest() == entry["sha256"]


def fetch(entry, cache):
    path = cache / entry["sha256"]
    if valid(path, entry):
        return path
    urls = list(dict.fromkeys([entry.get("mirror", entry["url"]), entry["url"]]))
    for url in urls:
        with tempfile.NamedTemporaryFile(dir=cache, delete=False) as partial:
            tmp = Path(partial.name)
            try:
                with urlopen(url, timeout=120) as response:
                    shutil.copyfileobj(response, partial)
                partial.flush()
                if not valid(tmp, entry):
                    raise ValueError(f'{url}: unexpected source size or SHA-256')
                os.replace(tmp, path)
                return path
            except (OSError, URLError, ValueError) as error:
                last_error = error
            finally:
                tmp.unlink(missing_ok=True)
    raise RuntimeError(f'could not verify {entry["file"]}') from last_error


def add(archive, name, path):
    header = tarfile.TarInfo("idroid-host-sources/" + name)
    header.size = path.stat().st_size
    header.mode = 0o755 if name.endswith(".py") else 0o644
    with path.open("rb") as stream:
        archive.addfile(header, stream)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, required=True, help="reusable directory of SHA-256-addressed downloads")
    parser.add_argument("--out", type=Path, required=True, help="output .tar file")
    args = parser.parse_args()
    manifest = json.loads((KIT / "host-sources.lock.json").read_text())
    entries = list(manifest["supplementary_sources"])
    for row in manifest["recipes"]:
        entries.extend(entry for entry in row["downloads"] if entry.get("role") != "build-toolchain")
    args.cache.mkdir(parents=True, exist_ok=True)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool:
        paths = list(pool.map(lambda entry: fetch(entry, args.cache), entries))
    with tempfile.NamedTemporaryFile(dir=args.out.parent, delete=False) as partial:
        output = Path(partial.name)
        try:
            with tarfile.open(fileobj=partial, mode="w", format=tarfile.GNU_FORMAT) as archive:
                for name in DOCUMENTS:
                    add(archive, name, KIT / name)
                for entry, path in sorted(zip(entries, paths), key=lambda pair: pair[0]["file"]):
                    add(archive, "upstream/" + entry["file"], path)
            partial.flush()
            os.replace(output, args.out)
        finally:
            output.unlink(missing_ok=True)
    with args.out.open("rb") as stream:
        print(f'{hashlib.file_digest(stream, "sha256").hexdigest()}  {args.out}')


if __name__ == "__main__":
    main()
