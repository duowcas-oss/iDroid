#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bundle the firmware-free AArch64 test and the Windows USB runner."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("test", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--revision", help="published source commit SHA")
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    repo = here.parents[2]
    rev = args.revision or subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
    if not re.fullmatch("[0-9a-f]{40}", rev):
        parser.error("invalid source revision")
    strip = next(Path(os.environ["ANDROID_NDK"]).glob("toolchains/llvm/prebuilt/*/bin/llvm-strip"))
    with tempfile.TemporaryDirectory() as workspace:
        output = Path(workspace) / "cputest"
        subprocess.run([strip, "-o", output, args.test], check=True)
        test = output.read_bytes()
    if (test[:6] != b"\x7fELF\x02\x01" or test[18:20] != b"\xb7\x00"
            or b"CPU consistency tested=" not in test or b"%s logical=%d physical=%d first=%d" not in test):
        parser.error("expected the ARM64 cputest executable")
    runner = here.joinpath("MateX6-check.cmd").read_text(encoding="utf-8")
    note = f"""Mate X6 处理器检查 · Panel 920

请完整解压，手机解锁并保持 USB 连接，在电脑上双击 MateX6-check.cmd。
若弹出 USB 调试授权，请核对是自己的电脑后再允许。
如果电脑上已有 platform-tools，可将该文件夹放在脚本旁边。
若没有可用的 ADB，脚本会从 Google 下载并校验，保存在本目录。

脚本只对一台华为 ICL-AL20 执行检查。它会读取应用版本和指定启动标记，
将程序临时放在手机的 /data/local/tmp 运行两次，最后删除本次测试程序。
不安装应用，不修改固件，不自动上传。请发回同一目录的 MateX6-result.txt。
通过代表 ADB shell 下的处理器测试成功。应用进程可用的核心可能不同。
本测试不启动 iOS，无法证明已进入桌面。

Source and build instructions (GPL-3.0-or-later)
https://github.com/duowcas-oss/iDroid/tree/{rev}/scripts/panel920
"""
    with ZipFile(args.output, "w", compression=ZIP_DEFLATED) as archive:
        archive.writestr("MateX6-check.cmd", runner.replace("\n", "\r\n").encode("utf-8"))
        archive.writestr("cputest", test)
        archive.writestr("cputest.sha256", hashlib.sha256(test).hexdigest() + "\n")
        archive.writestr("README.txt", note.replace("\n", "\r\n").encode("utf-8-sig"))
        archive.write(repo / "LICENSE", "LICENSE.txt")
    with ZipFile(args.output) as archive:
        if archive.testzip() is not None or archive.read("cputest") != test:
            raise RuntimeError("invalid USB bundle")


if __name__ == "__main__":
    main()
