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
    parser.add_argument("output", type=Path, nargs="?", default=Path("MateX6-USB-CPU-v2.zip"))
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
            or b"CPU consistency tested=" not in test or b"%s logical=%d physical=%d first=%d" not in test
            or b"guest PACGA threads=%s fork=%s inputs=%s layout=%s" not in test):
        parser.error("expected the v2 ARM64 cputest executable with the guest PACGA regression")
    runner = here.joinpath("MateX6-check.cmd").read_text(encoding="utf-8")
    # cmd.exe joins caret continuations into one line before starting Windows PowerShell.
    # Leave space for the expanded Windows path and account for UTF-8 too.
    if max(len(line.encode("utf-8")) for line in runner.replace("^\n", "").splitlines()) > 8000:
        parser.error("USB runner exceeds the Windows command length budget")
    note = f"""Mate X6 处理器检查 v2 · Panel 920

请把新版压缩包完整解压到独立目录，手机解锁并保持 USB 连接。
在电脑上双击新目录内的 MateX6-check.cmd。
若弹出 USB 调试授权，请核对是自己的电脑后再允许。
如果电脑上已有 platform-tools，可将该文件夹放在脚本旁边。
若没有可用的 ADB，脚本会从 Google 下载并校验，保存在本目录。

脚本只对一台华为 ICL-AL20 执行检查。它会读取应用版本和指定启动标记，
将程序临时放在手机的 /data/local/tmp 运行两次，最后删除本次测试程序。
不安装应用，不修改固件，不自动上传。请发回同一目录的 MateX6-result-v2.txt。

如何读报告
default 和 first 分别代表默认调度与单核运行。
probe 与 CPU consistency 记录原生指令表现。若 tested 小于 allowed，部分核心未能测试。
backend=software 代表使用软件实现，backend=native 代表使用原生指令。
guest PACGA 检查新版内核在线程间、父子进程间的结果，并检查输入变化与结果格式。
原生结果不一致时，软件实现仍有可能通过这四项检查。
本测试使用 ADB shell，可用核心可能与应用不同。未启动 iOS，仍须另测能否进入主屏。

Source and build instructions (GPL-3.0-or-later)
https://github.com/duowcas-oss/iDroid/tree/{rev}/scripts/panel920
"""
    with ZipFile(args.output, "w", compression=ZIP_DEFLATED) as archive:
        archive.writestr("MateX6-check.cmd", runner.replace("\n", "\r\n").encode("utf-8"))
        archive.writestr("cputest-v2", test)
        archive.writestr("cputest-v2.sha256", hashlib.sha256(test).hexdigest() + "\n")
        archive.writestr("README.txt", note.replace("\n", "\r\n").encode("utf-8-sig"))
        archive.write(repo / "LICENSE", "LICENSE.txt")
    with ZipFile(args.output) as archive:
        if (archive.testzip() is not None or archive.read("cputest-v2") != test
                or archive.read("cputest-v2.sha256").strip() != hashlib.sha256(test).hexdigest().encode()):
            raise RuntimeError("invalid USB bundle")


if __name__ == "__main__":
    main()
