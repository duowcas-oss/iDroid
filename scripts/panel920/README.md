# Panel 920 Android build

Panel 920 is an independent arm64 Android build based on [iDroid v0.5](https://github.com/tiann/iDroid/releases/tag/v0.5), commit `45d4d3555579f8559c50af30fed0b27c101c5cef`. The app uses the package `dev.matepanel.compat`, its own signing certificate and app data directory. The launcher and boot screen use the panel outline mark in this kit. Firmware setup runs from the app on the phone.

## 在 Mate X6 上验证

本分支另提供可选的 CPU 软件模拟方式。当前开发版在 24B156 参考测试中因缺少 iOS 进程容器策略查询而退出，尚不能用于进入主屏。包含该组件的本地构建会在 Mate X6 设置中显示「CPU 软件模拟（实验）」。[构建方法和测试结果](softvm/README.md)

已安装 Panel 920 的手机可直接打开相同签名的新版 APK，选择「更新」，然后用原有固件启动。用电脑安装时可以运行 `adb install -r Panel-920-v0.5.5-arm64.apk`。卸载应用或清除其数据会删除已准备的固件。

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
