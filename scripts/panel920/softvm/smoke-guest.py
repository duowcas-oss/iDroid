#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Boot the packaged guest and verify firmware handoff and shutdown without Apple files."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path, help="build-guest.py output directory")
    parser.add_argument("--qemu", default="qemu-system-aarch64")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as workdir:
        work = Path(workdir)
        root = work / "root"
        disks = work / "disks"
        cmd = [
            args.qemu, "-M", "virt", "-cpu", "max", "-accel", "tcg", "-smp", "1", "-m", "224",
            "-nodefaults", "-display", "none", "-serial", "stdio", "-no-reboot",
            "-kernel", str(args.assets / "linux"), "-initrd", str(args.assets / "initrd.gz"),
            "-append", "console=ttyAMA0 rdinit=/init loglevel=4 panic=1",
            "-netdev", "user,id=net,restrict=on", "-device", "virtio-net-device,netdev=net",
        ]
        for directory, tag in [(root, "panelguest"), (disks, "paneldisks")]:
            directory.mkdir(mode=0o700)
            if os.geteuid() == 0:
                os.chown(directory, 65534, 65534)  # Match an unprivileged app-owned export in CI.
            path = str(directory).replace(",", ",,")
            cmd.extend(["-fsdev", f"local,id={tag},path={path},security_model=none",
                        "-device", f"virtio-9p-device,fsdev={tag},mount_tag={tag}"])

        for present in (False, True):
            if present:
                (root / "sbin").mkdir()
                (root / "sbin/launchd").write_bytes(b"deliberately invalid test fixture\n")
                if os.geteuid() == 0:
                    os.chown(root / "sbin", 65534, 65534)
                    os.chown(root / "sbin/launchd", 65534, 65534)
                expected = r"panel920-vm: starting iOS /sbin/launchd with software graphics"
            else:
                expected = r"panel920-vm: read installed /sbin/launchd: No such file or directory"
            process = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, text=True, errors="replace", timeout=90)
            log = process.stdout
            print(log, end="")
            outcome = re.search(r"panel920-vm: iOS startup exited with status (\d+)", log)
            if (process.returncode != 0 or not re.search(expected, log) or not outcome
                    or int(outcome.group(1)) == 0 or "Power down" not in log):
                raise SystemExit("guest did not detect invalid firmware, report its outcome and shut down")
            if (not present and outcome.group(1) != "126") or (present and outcome.group(1) == "126"):
                raise SystemExit("the failure occurred at an unexpected stage")
    print("PASS: absent firmware, ikernel handoff, invalid firmware and guest poweroff")


if __name__ == "__main__":
    main()
