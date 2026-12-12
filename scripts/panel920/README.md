# Panel 920 Android build

Panel 920 is an independent arm64 Android build based on [iDroid v0.5](https://github.com/tiann/iDroid/releases/tag/v0.5), commit `45d4d3555579f8559c50af30fed0b27c101c5cef`. The app uses the package `dev.matepanel.compat`, its own signing certificate and app data directory. The launcher and boot screen use the panel outline mark in this kit. Firmware setup runs from the app on the phone.

## 在 Mate X6 上验证

**第 7 版为开发构建。** 运行时会在启动时读取允许的 CPU 集合，按能完整核对的同核线程列表统计物理核心。读不到列表时，每个逻辑处理器各算一个物理核。单核试验会先验证绑定结果，再让两张 commpage、Mach 和 sysctl 同时报告一个逻辑处理器和一个物理核。只验证过绑定的旧版试验若有匹配的桌面失败记录，允许在新版再试一次。新版仅在主屏就绪、启动标识吻合、绑定和单核报告都正确时沿用该核心。

ARM64 虚拟机验证了处理器接口。尚无 Mate X6 进入主屏的结果。本分支还缺少 iOS 进程容器策略查询的实现。24B156 的[软件模拟参考测试](softvm/README.md)在这一步退出，并未进入桌面。原生模式共用这部分内核代码。请保留旧版数据，只有同签名的 APK 才能直接更新。卸载或清除数据会删除已准备的固件。

### USB 检查

在已开启 USB 调试并授权的 Windows 电脑上，完整解压测试包，双击 `MateX6-check.cmd`。仅支持单台华为 ICL-AL20。脚本优先使用本地 ADB，找不到时从 Google 下载并核对平台工具。检查会在手机的临时目录运行 `cputest`，完成后清除测试程序。报告 `MateX6-result.txt` 保存在电脑本地，不会自动上传。

测试会分别在允许的 CPU 集合和其中一个 CPU 上检查内核接口，比较各 CPU 的时钟频率寄存器，并在支持 PACGA 时检查同一进程中固定输入的计算结果是否一致。报告仅保留检查结果、版本和指定的故障标记。ADB shell 和应用可用的 CPU 集合可能不同。即使通过，也还需在实际应用中验证系统启动。

### 历史版本与真机现象

在 Mate X6 上，0.5-panel920.1 已经成功启动 Maleoon 920 图形服务。随后 `launchd` 在固件 24B156 的 Objective-C 方法缓存初始化阶段退出。0.5-panel920.2 会读取上次的启动日志。如果与这个故障吻合，下次启动就使用该固件自带的动态方法缓存，并记住这一选择。首次安装时如果刚出现同一故障，再启动一次即可试用这个模式。

安装测试 APK 后打开 **Panel 920**。在向导的「图形」页查看检测结果。如果原版固件已占用大部分空间，可在设备检查页选「只检测 GPU，暂不安装固件」。这一步直接打开手机的 Vulkan 驱动，不需要固件。

在 0.5-panel920.2 的一次真机启动中，SpringBoard 和 backboardd 都在 CoreFoundation 的同一位置退出，随后 launchd 终止。遇到这组错误时，应用会在已有固件中测试字符串、字典、跨线程读取和运行循环。0.5-panel920.3 在 Mate X6 上准备测试文件时遇到了 `AccessDeniedException`。0.5-panel920.4 改用固件准备程序已建好的 `/private/var/tmp` 目录。若上一版曾因这一错误错过测试，升级后打开应用即可自动补测一次。

这次独立测试可能给启动增加约半分钟。如果默认调度下两次复现相同错误、在同一个 CPU 上两次通过，应用会用这个 CPU 尝试完整启动。

在 Mate X6（ICL-AL20）上，第四版的独立测试已在默认调度下通过，但完整启动时桌面和显示服务仍在 CoreFoundation 的同一位置退出。第五版能识别这一组合，然后让 `launchd` 和它启动的系统服务一起在一个允许的 CPU 上尝试一次完整启动。只有当虚拟系统报告进入主屏幕、且本次启动的日志确认了实际使用的 CPU 后，后续启动才沿用该 CPU。如果这次尝试失败或中断，下次打开应用会恢复默认调度。Mate X6 的实际桌面结果仍待真机验证。

- 显示「GPU 兼容模式」表示图形进程已经建立连接。支持的应用使用 GPU，系统界面由 CPU 合成。
- 如果准备启动 iOS，使用 Panel 920 自己的固件向导。它与原版分别保存固件，可以并排安装。
- 如果检测失败或启动后退出，长按 Panel 920 图标，选「设置」→「分享日志」。`gpu-probe.log` 记录检测，`gpu-host.log` 记录启动时的 GPU 选择，`cf-workload.log` 记录调度对照的结果。再次打开应用会生成新的 `ikernel.log`；如果应用已观察到上一次启动失败，压缩包还会包含 `ikernel-previous-failed-boot.log`，保留那次日志最后 1 MiB。

## Compatibility tests

With five Vulkan features disabled and the three reported workgroup limits set to 512 on Mesa lavapipe, the standard profile reproduced all eight refusals. The phone apps profile created a Vulkan device and queue, submitted a command buffer, and waited for completion. The modified compiler also translated the project's buffer-backed colored triangle. Both stages passed SPIR-V validation without the Int64 capability. A 32 × 32 offscreen draw and a zero-length buffer test each returned the same image bytes as the full profile.

Shaders or operations that still need an unavailable feature can fail individually. The guest compositor stays on the CPU. A complete iOS boot and physical display output still require a handset test.

## Build

Use the source tree with the compatibility patches applied. The commands below assume the shell's current directory is that source tree. Point `KIT` at the directory containing this README, `compat-build.py` and `BootAnimation.java`. The build uses Python 3, JDK 21, Android SDK platform 36, SDK Build Tools 36.0.0, NDK r29, CMake, Ninja and the Rust nightly pinned in the source tree. Set `ANDROID_HOME`, `ANDROID_NDK` and `JAVA_HOME` to the installed toolchains, and add `$JAVA_HOME/bin` to `PATH`.

Download the upstream v0.5 release APK. Its SHA-256 is `6e5079828526072a94c3fdef3dc7671f366d9bcd2f9b557ef8b2d9fefd0860c8`. Its unmodified guest drivers, helpers, notices and auxiliary Android libraries are reused. The kernel, GPU runtime, compile helper, Java, display JNI library, and display relay come from the patched source tree and this kit. As in the upstream recipe, the kernel retains its debugging symbols and the two GPU binaries are stripped before packaging.

```sh
export PATH="$JAVA_HOME/bin:$PATH"
export KIT="$PWD/scripts/panel920"
scripts/gpu-sources.sh reims-vgpu metal2vulkan
export RUSTUP_TOOLCHAIN=nightly-2026-11-03
rustup target add --toolchain "$RUSTUP_TOOLCHAIN" aarch64-linux-android
scripts/build.sh
scripts/build-gpu.sh lib
```

Use an Android signing key under your control. To create a new independent test key, run the following command and follow the password prompt. Keep the keystore private. Supply its password through the environment variable `PANEL920_STOREPASS` for the packaging command. The tool accepts an alternate key alias with `--key-alias`.

```sh
keytool -genkeypair -keystore panel920.p12 -storetype PKCS12 \
  -alias panel920 -keyalg RSA -keysize 3072 -validity 3650 \
  -dname "CN=Panel 920 independent test"
```

Set `SEED_APK` and `KIT` to the paths described above. Run the following from the patched source directory.

```sh
python3 "$KIT/compat-build.py" \
  --repo "$PWD" --official-apk "$SEED_APK" \
  --kernel build/android/ikernel \
  --gpu-library build/gpu/dist/lib/libreims_vgpu.so \
  --compiler build/gpu/dist/bin/reims-vgpu-compile \
  --android-jar "$ANDROID_HOME/platforms/android-36/android.jar" \
  --build-tools "$ANDROID_HOME/build-tools/36.0.0" --ndk "$ANDROID_NDK" \
  --keystore panel920.p12 --out Panel-920-arm64.apk
```

The command verifies the input APK digest, aligns the new APK and verifies its signatures. It then reopens the signed APK to check its package name, label, architecture, packaged native files, unchanged upstream assets, and DEX compatibility markers. Its final line gives the file's SHA-256. Android requires the same signing identity for in-place updates. The APK distributed for this experiment has its own test certificate.

The Android APK retains upstream's debuggable manifest setting for local diagnostics. A release signature check and a cross-compilation cannot confirm that an individual phone's driver will create the required Vulkan device or boot its firmware.


## Reproduce the processor checks

With the JDK and NDK set up as above, run the following in the repository root.

```sh
tests/host/matex6-boot.sh
scripts/build.sh
cmake --build build/android --target cputest
python3 scripts/panel920/phone/package.py build/android/cputest build/android/MateX6-USB-CPU.zip
```

The Java checks exercise the production boot planner with stubbed Android services and crash classification. The static ARM64 test links the production kernel and uses its BSD dispatch, Mach host service and commpages without loading firmware. In an ARM64 Linux test VM run `./cputest` and `./cputest first`. On a four-thread VM with two threads per core, also try `taskset -c 0,1 ./cputest` and `taskset -c 1,3 ./cputest`. When those siblings are paired 0–1 and 2–3, expect 2/1 and 2/2 logical/physical CPUs respectively. `taskset -c 1,3 ./cputest 0` should exit 2 without selecting another CPU.
