#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the Panel 920 production-kernel and public CFBundle guest USB test."""
import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("guest", type=Path)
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
        out = Path(workspace) / "ikernel-cf"
        subprocess.run([strip, "-o", out, args.kernel], check=True)
        kernel = out.read_bytes()
    if (kernel[:6] != b"\x7fELF\x02\x01" or kernel[18:20] != b"\xb7\x00"
            or not all(token in kernel for token in (
                b"ikernel: PACGA backend=%s", b"ikernel: PACGA CoreFoundation executed",
                b"ikernel: PACGA CoreFoundation images=%zu sites=%zu",
                b"guest policy evaluator unavailable:", b"--panel-port", b"--scratch"))
            or b"--simulate-mismatch" in kernel):
        parser.error("expected the production arm64 ikernel with CF execution reporting")
    guest = args.guest.read_bytes()
    if (len(guest) < 32 or struct.unpack_from("<IIII", guest) != (0xfeedfacf, 0x0100000c, 0, 2)
            or not all(token in guest for token in (
                b"CFBUNDLE START", b"CFBUNDLE READ CoreFoundation", b"CFBUNDLE READ Foundation",
                b"CFBUNDLE READ SpringBoard", b"CFBUNDLE PASS", b"_CFBundleGetInfoDictionary",
                b"_pthread_create", b"_pthread_join")) or b"CFPROBE START" in guest):
        parser.error("expected standalone arm64 cfbundles")
    runner = here.joinpath("MateX6-CF.cmd").read_text(encoding="utf-8")
    if max(len(line.encode("utf-8")) for line in runner.replace("^\n", "").splitlines()) > 7800:
        parser.error("Windows PowerShell command too long")
    script = here.joinpath("run-cf.sh").read_text(encoding="utf-8")
    subprocess.run(["sh", "-n"], check=True, input=script, text=True)
    note = f"""Mate X6 · Panel 920 第 9 版内核 · CoreFoundation 跨线程测试

在连接 Mate X6 的 Windows 电脑上，把整个压缩包解压到新文件夹。保持手机解锁。
测试期间请勿打开 Panel 920。双击 MateX6-CF.cmd，等窗口提示结束。
如果手机询问是否允许 USB 调试，请确认电脑是你自己的再允许。
将同一文件夹内的 MateX6-CF-result.txt 发回对话即可，无需发送固件或手机日志。

仅限已准备好固件的可调试版 dev.matepanel.compat 和单台华为 ICL-AL20。
脚本优先使用已有 ADB，找不到时会从 Google 下载并校验平台工具。
程序核对传输前后的 SHA-256，然后临时运行新内核，读取手机已有的系统组件。
若能核对已安装的第 4 版内核，也会用它做一次对照。两次运行使用各自的工作目录。
脚本不安装或卸载 APK，不更换系统组件，不清除应用数据，不自动上传报告。
临时文件会在正常结束时清理，运行中请保持 USB 连接。

报告里的 new 代表本次内核，installed4 代表可选的旧版对照。
images 和 sites 说明加载时找到的镜像及指令数量，executed 表示实际完成过该指令的软件计算。
MX6CF PASS 表示本次内核下三组读取都按顺序完成且程序正常退出。
此项检查只读取组件信息，不运行桌面。container-query 表示来宾容器查询失败。
若未出现 CFBUNDLE START，程序可能在初始化阶段就已退出。

Source and build instructions (GPL-3.0-or-later)
https://github.com/duowcas-oss/iDroid/tree/{rev}/scripts/panel920
"""
    files = {
        "MateX6-CF.cmd": runner.replace("\n", "\r\n").encode(),
        "ikernel-cf": kernel, "cfbundles": guest, "run-cf.sh": script.encode(),
        "README.txt": note.replace("\n", "\r\n").encode("utf-8-sig"),
        "LICENSE.txt": (repo / "LICENSE").read_bytes(),
    }
    with ZipFile(args.output, "w", compression=ZIP_DEFLATED) as archive:
        for name, data in files.items():
            archive.writestr(name, data)
    with ZipFile(args.output) as archive:
        if archive.testzip() or {name: archive.read(name) for name in archive.namelist()} != files:
            raise RuntimeError("USB archive failed verification")


if __name__ == "__main__":
    main()
