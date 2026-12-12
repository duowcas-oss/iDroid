#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the handset script in a disposable app directory using simulated transcripts."""
from pathlib import Path
import subprocess
import tempfile

SCRIPT = Path(__file__).resolve().parents[2] / "scripts/panel920/phone/run-cf.sh"
NONCE = "abcd" * 8
BUNDLES = """CFBUNDLE START
CFBUNDLE CREATE CoreFoundation
CFBUNDLE READ CoreFoundation
CFBUNDLE CREATE Foundation
CFBUNDLE CREATE SpringBoard
CFBUNDLE READ Foundation
CFBUNDLE READ SpringBoard
CFBUNDLE PASS
"""
BACKEND = "ikernel: PACGA backend=software\n"
LOADED = BACKEND + "ikernel: PACGA CoreFoundation images=1 sites=4\n"
EXECUTED = LOADED + "ikernel: PACGA CoreFoundation executed\n"


def run(trace, returncode, marker, passed=False, failure=None):
    with tempfile.TemporaryDirectory() as tmp:
        home = Path(tmp) / "dev.matepanel.compat"
        files = home / "files"
        root = files / "root"
        work = files / ("mx6cf-" + NONCE)
        guest_tmp = root / "private/var/tmp"
        for d in (work, root / "System/Library/CoreServices", root / "sbin", guest_tmp):
            d.mkdir(parents=True)
        for f in (root / "System/Library/CoreServices/SystemVersion.plist", root / "sbin/launchd",
                  files / "ikernel.log", guest_tmp / "existing", work / "cfbundles"):
            f.write_text("unchanged")
        fake = work / "ikernel-cf"
        fake.write_text("""#!/bin/sh
set -eu
[ "$1" = --root ] && [ "$3" = --scratch ] && [ "$PWD" = "$4" ] || exit 44
[ "$5 $6 $7 $8" = '--panel-port 0 --log missing' ] || exit 45
root=$2
shift 8
[ "$1 $2" = '-e OBJC_DISABLE_PREOPTIMIZED_CACHES=YES' ] || exit 46
[ "$(cat "$root$3")" = unchanged ] || exit 47
echo 'sensitive-path'
echo 'MX6CF PASS'
cat <<'END'
""" + trace + "\nEND\nexit " + str(returncode) + "\n")
        fake.chmod(0o700)
        if failure == "collision":
            (guest_tmp / ("mx6cf-" + NONCE + ".macho")).write_text("unrelated")
        if failure == "symlink":
            guest_tmp.rename(guest_tmp.parent / "backup")
            guest_tmp.symlink_to("backup", target_is_directory=True)
        if failure == "cleanup":
            fake.write_text(fake.read_text().replace("echo 'sensitive-path'",
                'item="$root$3"\nrm "$item"\nmkdir "$item"'))
        def snapshot():
            return {p.relative_to(home): p.read_bytes() for p in home.rglob("*") if p.is_file()}
        before = snapshot()
        proc = subprocess.run(["sh", str(SCRIPT), NONCE], text=True, capture_output=True,
                              cwd=home, timeout=10)
        out = proc.stdout
        assert (proc.returncode == 0) == passed and marker in out, (out, proc.stderr)
        assert out.splitlines().count("MX6CF PASS") == int(passed)
        assert "sensitive-path" not in out and str(home) not in out
        assert not (work / "scratch").exists() and before == snapshot()
        print("ok", marker, failure or "")


run(EXECUTED + BUNDLES, 0, "coverage=software-executed", True)
run(LOADED + BUNDLES, 0, "coverage=loaded-only", True)
run(BACKEND + BUNDLES, 0, "coverage=unobserved", True)
run("ikernel: PACGA backend=native\n" + BUNDLES, 0, "coverage=native", True)
run(BUNDLES, 0, "issue=no-backend")
run(EXECUTED + "CFBUNDLE PASS", 0, "issue=incomplete")
run(EXECUTED + BUNDLES * 2, 0, "issue=incomplete")
run(EXECUTED + BUNDLES, 5, "issue=nonzero")
run(LOADED + "guest policy evaluator unavailable: Sandbox call 42\n"
    "ikernel: abort_with_payload sandbox_get_container_expected() failed: -1", 134, "issue=container-query")
run(EXECUTED + "ikernel: fatal guest breakpoint (test): CoreFoundation+0xc9ac, BRK #0xc470", 134,
    "issue=original-breakpoint")
run(LOADED, 137, "issue=timeout-or-kill")
run(BACKEND + "ikernel: fatal:\ncache dir /sensitive-path: No such file or directory", 134,
    "issue=cache-unavailable")
run("", 126, "issue=execute")
run("", 0, "error=collision", failure="collision")
run("", 0, "error=directory", failure="symlink")
run(EXECUTED + BUNDLES, 0, "error=cleanup", failure="cleanup")
