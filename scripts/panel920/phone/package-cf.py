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
    parser.add_argument("--reference", type=Path, required=True, help="unmodified revision 7 kernel")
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
        subprocess.run([strip, "-o", out, args.reference], check=True)
        reference = out.read_bytes()
    if (reference[:6] != b"\x7fELF\x02\x01" or reference[18:20] != b"\xb7\x00"
            or b"ikernel: PACGA backend=" in reference or not all(token in reference for token in (
                b"guest policy evaluator unavailable:", b"ikernel: guest CPUs logical=",
                b"ikernel: fatal guest breakpoint (", b"--scratch", b"--panel-port"))):
        parser.error("expected the arm64 revision 7 control")
    if (kernel[:6] != b"\x7fELF\x02\x01" or kernel[18:20] != b"\xb7\x00"
            or not all(token in kernel for token in (
                b"ikernel: PACGA backend=%s", b"ikernel: PACGA CoreFoundation executed",
                b"ikernel: PACGA CoreFoundation images=%zu sites=%zu",
                b"ikernel: PACGA first execution=%s", b"  guest frame %d: %s+0x%llx",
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
    note = f"""Mate X6 · Panel 920 第 10 版内核 · 启动断点与跨线程对照测试

在连接 Mate X6 的 Windows 电脑上，把整个压缩包解压到新文件夹。保持手机解锁。
测试期间请勿打开 Panel 920。双击 MateX6-CF.cmd，等窗口提示结束。
如果手机询问是否允许 USB 调试，请确认电脑是你自己的再允许。
结果保存在本目录的 MateX6-CF-v10.txt。无需发送固件或手机完整日志。

也可以在连接手机的 Windows 上，将本文件夹作为本地项目交给 Codex。
建议发给本地会话的指令
请先核对当前文件夹的 README.txt 和脚本。在 Windows 本机确认 ADB 只连接了一台
华为 ICL-AL20 后，运行本项目的 MateX6-CF.cmd，读取 MateX6-CF-v10.txt 并解释结果。
运行前设置临时环境变量 MATEX6_NO_PAUSE=1。不要卸载应用、清除数据或改动固件。

仅限已准备好固件的可调试版 dev.matepanel.compat 和单台华为 ICL-AL20。
脚本优先使用已有 ADB，找不到时会从 Google 下载并校验平台工具。
程序核对传输前后的 SHA-256，然后临时运行新内核，读取手机已有的系统组件。
程序会使用相同权限策略的第 7 版内核做一次对照。两次运行使用各自的工作目录。
脚本不安装或卸载 APK，不更换系统组件，不清除应用数据，不自动上传报告。
临时文件会在正常结束时清理，运行中请保持 USB 连接。

报告里的 new 代表本次内核，reference7 代表未引入 PACGA 适配的第 7 版对照。
breakpoint 和 brk 标明出错的组件位置和断点编号。frame 是识别到的调用位置。
first execution 记录哪个模块首先完成了软件 PACGA 计算。未出现此行时不能判定已执行。
images 和 sites 说明加载时找到的镜像及指令数量，executed 表示实际完成过该指令的软件计算。
MX6CF PASS 表示本次内核下三组读取都按顺序完成且程序正常退出。
此项检查只读取组件信息，不运行桌面。container-query 表示来宾容器查询失败。
若未出现 CFBUNDLE START，程序可能在初始化阶段就已退出。

Source and build instructions (GPL-3.0-or-later)
https://github.com/duowcas-oss/iDroid/tree/{rev}/scripts/panel920
Reference kernel source (GPL-3.0-or-later)
https://github.com/duowcas-oss/iDroid/tree/fcbd715e01a7a2445318d3122aed125b472a8437
"""
    files = {
        "MateX6-CF.cmd": runner.replace("\n", "\r\n").encode(),
        "ikernel-cf": kernel, "ikernel-ref": reference, "cfbundles": guest, "run-cf.sh": script.encode(),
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
