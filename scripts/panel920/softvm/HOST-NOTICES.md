# Android host for the optional software CPU

The optional host runs upstream QEMU 11.1.4 with Android patches from Termux. The Linux guest and its source are described in GUEST-SOURCES.md. The app supplies the guest kernel and initramfs. QEMU runs in the ordinary app process sandbox as a separate executable.

## Build the host

On Linux with Python 3.11 or newer, dpkg-deb, zstd and xz support, run these commands from this directory. Choose a new output directory on each build.

```sh
python3 build-host.py --cache ./deb-cache --out ./payload/native
python3 collect-host-sources.py --cache ./source-cache --out ./android-host-sources.tar
```

The host assembler verifies 59 ARM64 Termux packages and 70 extracted ELF files against host-packages.lock.json. It shortens dynamic library filenames for APK extraction and sets dynamic search paths to `$ORIGIN`. It preserves loadable segment offsets and alignment. The lock gives the hashes and exact package member before modification and the SHA-256 of the emitted file. The only external ELF dependencies are Android’s public libc, libm, libdl and liblog.

The package identifiers and versions come from Termux’s stable aarch64 repository. The pinned Packages index and InRelease digests identify the signed snapshot. At lock creation, GnuPG verified the InRelease signature with fingerprint `CC72CF8BA7DBFA0182877D045A897D96E57CF20C`. Download URLs can rotate when the Termux repository drops an old version. A cached copy with the pinned digest can be reused.

## Corresponding host sources and attribution

`android-host-sources.tar` contains the 60 upstream archives declared by the pinned recipes for the source-built libraries, including the original QEMU source release, and the full Termux build system, Android patches and packaged sources. Two Termux Android compatibility libraries are built from C and header files in the recipe tree. For PulseAudio, the archive is the source tree of release v17.0 at commit `1f020889c9aa44ea0f63d7222e8c2b62c3f45f68`. Termux’s own copyright and license files are included in its source archive. Licenses and notices from the upstream archives and Android NDK are collected in `licenses/HOST-LICENSES.txt.gz`. Read this file with `gzip -dc`.

The libc++ package uses the Android NDK r30 ARM64 shared runtime. The source collection includes the AOSP libc++, libc++abi, libunwind, compiler-rt, runtime CMake trees and Android LLVM build scripts. The LLVM source revision recorded in the binary is `9f872551d3c681d06fd303b36f16ed5c274735eb`. NDK r30 identifies clang r574158c. Its clang_source_info.md names LLVM base `2d287f51eff2a5fbf84458a33f7fb2493cf67965` and Android patches at `9e20ac0b949feedcfe3da791189310f6ebcbc7a8`. The release manifest and the NDK build-toolchain URL/size/digest are in host-sources.lock.json. The source collection records the original NDK input separately to keep the binary toolchain out of the archive.

Each package maps to its Termux recipe and package-level license declaration in host-packages.lock.json. Original license files and per-file notices govern their respective components. QEMU includes GPLv2 and other licensed code. Termux lists Berkeley DB 18.1.40 under AGPL-3.0-only. Android libc++ carries LLVM notices. The ELF files retain their upstream copyright holders. This project’s Android packaging changes are in build-host.py.

To rebuild from upstream source, extract the pinned Termux tree and follow its build instructions. For example, run `./build-package.sh -a aarch64 qemu-system-x86-64-headless` in the corresponding Termux Docker build environment to build the package family that includes the AArch64 emulator. Select the other recipes and input versions from both lock files. The exact packaged inputs have been verified by digest. Independent recompilation of the entire Termux repository and the NDK has not been tested.

- Termux recipes and Android patches — https://github.com/termux/termux-packages/tree/50bbf2772525568076e229083a1d3f085e3975ca
- Upstream QEMU source — https://download.qemu.org/qemu-11.1.4.tar.xz
- Android LLVM sources — https://android.googlesource.com/toolchain/llvm-project/+/9f872551d3c681d06fd303b36f16ed5c274735eb/
