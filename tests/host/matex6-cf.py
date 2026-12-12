#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the handset script in a disposable app directory using simulated transcripts."""
from pathlib import Path
import subprocess
import tempfile

SCRIPT = Path(__file__).resolve().parents[2] / "scripts/panel920/phone/run-cf.sh"
NONCE = "abcd" * 8
FAULT = f"ikernel: fatal guest breakpoint (/private/var/tmp/mx6cf-{NONCE}.macho pid 100): "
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


def run(trace, returncode, marker, passed=False, failure=None, reference=("", 133)):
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
        preamble = """#!/bin/sh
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
"""
        fake = work / "ikernel-cf"
        control = work / "ikernel-ref"
        for target, (output, code) in ((fake, (trace, returncode)), (control, reference)):
            target.write_text(preamble + output + "\nEND\nexit " + str(code) + "\n")
            target.chmod(0o700)
        if failure == "no-reference":
            control.unlink()
        if failure == "permissions":
            control.chmod(0o600)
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
        assert "sensitive-path" not in out and str(home) not in out and NONCE not in out
        if not failure:
            assert "MX6CF new exit=" + str(returncode) in out
            assert "MX6CF reference7 exit=" + str(reference[1]) in out
        elif failure in ("permissions", "no-reference"):
            assert "MX6CF new exit=" not in out
        assert not (work / "scratch").exists() and before == snapshot()
        print("ok", marker, failure or "")
        return out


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
run("", 0, "error=files", failure="no-reference")
run("", 0, "error=permissions", failure="permissions")

original = FAULT + "CoreFoundation+0xc9ac, BRK #0xc470"
other = FAULT + "libsystem_secinit.dylib+0x1034, BRK #0x1"
frames = """  frame  0 0x1deadcafe
  guest frame 0: dyld+0x3434
  guest frame 2: libobjc.A.dylib+0x54
  guest frame 3: libsystem_containermanager.dylib+0x4a
  guest frame 5: main+0x4
  guest frame 6: main+0x1950
  guest frame 4: sensitive-path+0x40
  guest frame 4: /sensitive-path/CoreFoundation+0x3
  guest frame 4: CoreFoundation+0x1deadcafe
  guest frame 4: dyld+0x3456 sensitive-path
  breakpoint image: /sensitive-path/dyld (image base 0x1deadcafe)
"""
out = run(LOADED + frames + other, 133, "issue=other-breakpoint", reference=(original, 133))
assert "MX6CF new breakpoint=libsystem_secinit.dylib+0x1034 brk=0x1" in out
assert "MX6CF reference7 breakpoint=CoreFoundation+0xc9ac brk=0xc470" in out
assert "MX6CF new coverage=loaded-only" in out
assert "1deadcafe" not in out and "1950" not in out
assert [s for s in out.splitlines() if " frame=" in s] == [
    "MX6CF new frame=0 site=dyld+0x3434", "MX6CF new frame=2 site=libobjc.A.dylib+0x54",
    "MX6CF new frame=3 site=libsystem_containermanager.dylib+0x4a", "MX6CF new frame=5 site=main+0x4"]
out = run(FAULT + "pc 0x1deadcafe, BRK #0xffff", 133, "breakpoint=unresolved brk=0xffff")
assert "1deadcafe" not in out
run(FAULT + "sensitive-path+0x44, BRK #0x10000", 133, "breakpoint=unresolved brk=unavailable")
run(FAULT + "dyld+0x18", 133, "breakpoint=dyld+0x18 brk=unavailable")
out = run(FAULT.replace(NONCE, "0"*32) + "dyld+0x18", 133, "issue=other-breakpoint")
assert "breakpoint=" not in out
for image in ("cache", "dyld", "main", "CoreFoundation"):
    notices = "guest policy evaluator unavailable: Sandbox call 2\n" * 60
    hit = "ikernel: PACGA first execution=" + image
    out = run(LOADED + notices + "ikernel: PACGA first execution=sensitive-path\n" +
              hit + "\n" + BUNDLES, 0, hit, True, reference=(other, 133))
    assert out.count("Sandbox call 2") == 8 and "MX6CF new CFBUNDLE PASS" in out
out = run(other, 133, "MX6CF new issue=other-breakpoint", reference=(BUNDLES, 0))
assert "MX6CF reference7 bundles=ok" in out
