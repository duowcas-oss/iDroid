#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package the USB test for the signed Panel 920 software CPU build."""
import argparse
import hashlib
from pathlib import Path
from tempfile import NamedTemporaryFile
import zipfile

TEMPLATES = Path(__file__).resolve().parent / "templates"
ROOT = "Panel920-MateX6-CPU-Test"


def template(name):
    return (TEMPLATES / name).read_text(encoding="utf-8")


def device_script(private_mode, shell_mode, digest):
    # The outer shell can launch the Activity. Only the package UID can inspect
    # the guest and publish the one-use request. Pass the inner script through stdin.
    return (template("identity.sh") + "\nprivate_source=$(cat <<'PRIVATE'\n"
            + template("private.sh") + template(private_mode)
            + "PRIVATE\n)\nas_app() { printf '%s\\n' \"$private_source\" | app sh -s -- \"$@\"; }\n"
            + template(shell_mode).replace("@APK_SHA256@", digest)).encode()


def windows_text(text):
    return text.replace("\n", "\r\n").encode("utf-8")


def build(args):
    apk = args.apk.read_bytes()
    digest = hashlib.sha256(apk).hexdigest()
    if digest != args.sha256.lower():
        raise SystemExit("The supplied APK does not match --sha256")
    readme = template("readme.zh.txt").replace("@HOST_SOURCE_URL@", args.host_source_url)
    readme = readme.replace("@LINUX_SOURCE_URL@", args.linux_source_url)
    files = {
        "Panel920-CPU-Test.cmd": windows_text(template("Panel920-CPU-Test.cmd.in").replace("@APK_SHA256@", digest)),
        "preflight.sh": device_script("check.run", "pre.run", digest),
        "boot.sh": device_script("select.run", "boot.run", digest),
        "使用说明.txt": b"\xef\xbb\xbf" + windows_text(readme),
        "Panel-920-v0.5.6-arm64.apk": apk,
    }
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=args.out.parent, delete=False) as temp:
        temp_path = Path(temp.name)
    try:
        with zipfile.ZipFile(temp_path, "w") as archive:
            for name, data in files.items():
                entry = zipfile.ZipInfo(f"{ROOT}/{name}")
                entry.compress_type = zipfile.ZIP_STORED if name.endswith(".apk") else zipfile.ZIP_DEFLATED
                entry.external_attr = 0o100644 << 16
                archive.writestr(entry, data)
        temp_path.replace(args.out)
    finally:
        if temp_path.exists():
            temp_path.unlink()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apk", type=Path, required=True)
    parser.add_argument("--sha256", required=True, help="expected SHA-256 of the signed revision 6 APK")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--host-source-url", required=True)
    parser.add_argument("--linux-source-url", required=True)
    build(parser.parse_args())
