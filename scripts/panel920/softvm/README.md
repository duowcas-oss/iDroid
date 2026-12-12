# Mate X6 experimental software CPU

**Current boot result.** In the strict 24B156 reference run, the genuine `/sbin/launchd` called `sandbox_get_container_expected()` during initialization. The guest lacks a provider for that Apple policy query. Initialization failed and the guest exited with status 134 before producing a display frame. The experimental APK is currently unsuitable for a handset installation intended to reach the Home Screen.

The Mate X6 handset log from revision 4 shows a different, later failure. SpringBoard and backboardd both reached CoreFoundation's object integrity check at offset `0xc9ac`. The fixes below address independent runtime defects. Their effect on that handset failure is unverified.

| Runtime change | ARM64 regression result |
| --- | --- |
| Preserve a live shared-lock owner when Linux returns an interrupted, failed or incomplete thread-status read | Four previously failing cases passed. Eight processes completed 1,600,000 protected increments, and three waiters recovered after an actual owner death. |
| Clear inherited event-manager ownership when resetting the child’s worker pool after fork | With the old code the child timed out. With the fix both the child and the original parent received their respective events. |
| Report the backing filesystem’s support for atomic swap and exclusive rename | ext4 and tmpfs performed the operations. On the 9p share, unsupported operations left both names intact, and exclusive rename onto an existing file reported that the destination exists. |

The same 24B156 reference firmware was booted again with all three changes. Both the original and updated kernels stopped at the container-policy query above. The Android software-CPU error view now retains the specific PID 1 abort message when one was recorded.

This branch adds a second way to run the prepared iPhone 24B156 installation on a Huawei Mate X6 (ICL-AL20). In an APK built with the optional payload, the Android settings have a **CPU 软件模拟（实验）** switch. It defaults to off. Enabling it restarts the guest inside a two-vCPU QEMU TCG machine with 2048 MiB of RAM. The firmware stays in the app's existing root and disk directories. Switching the setting off returns to the native backend.

The guest uses software rendering. The app connects to its framebuffer, input and audio ports through Android loopback. Android-specific camera and hardware display sockets do not cross the VM boundary. Guest internet access is disabled for this experiment. Startup time, interactive performance and successful Home Screen display on the Mate X6 still need physical testing.

## Build a private test APK

Follow the [Panel 920 native build instructions](../README.md#build) through building ikernel and the GPU components, and set up the same APK seed and signing key. The host assembler requires Python 3.11 or later and `dpkg-deb`. The guest builder also uses NDK r29 and `unsquashfs` from squashfs-tools.

```sh
export KIT="$PWD/scripts/panel920"
export VM_PAYLOAD="$PWD/build/panel920-softvm"
python3 "$KIT/softvm/build-host.py" \
    --cache "$PWD/build/termux-debs" --out "$VM_PAYLOAD/native"
python3 "$KIT/softvm/build-guest.py" \
    --ndk "$ANDROID_NDK" --ikernel build/android/ikernel --out "$VM_PAYLOAD"
python3 "$KIT/compat-build.py" \
    --repo "$PWD" --official-apk "$SEED_APK" --kernel build/android/ikernel \
    --gpu-library build/gpu/dist/lib/libreims_vgpu.so \
    --compiler build/gpu/dist/bin/reims-vgpu-compile \
    --android-jar "$ANDROID_HOME/platforms/android-36/android.jar" \
    --build-tools "$ANDROID_HOME/build-tools/36.0.0" --ndk "$ANDROID_NDK" \
    --keystore panel920.p12 --out Panel-920-softvm-arm64.apk \
    --software-vm "$VM_PAYLOAD"
```

The host assembler creates a new `native` directory. For a repeat build, choose a new output directory or reuse verified output. The optional package now shares version code 7 with the native development build and carries the -softvm suffix. It uses the same application ID as the native version. An in-place update requires the original signing key. The CPU switch also permits testing native mode from the same installation.

## Reproduce the guest bootstrap test

With stock `qemu-system-aarch64` installed on the build machine, run `python3 scripts/panel920/softvm/smoke-guest.py "$VM_PAYLOAD"`. This uses a temporary directory, checks the missing-firmware and invalid-firmware paths, and waits for guest poweroff. It requires no Apple files.

During development a reference configuration stalled in the 24B156 timezone initializer. A thread snapshot showed `write(2, ..., 8)` blocked on a full Unix datagram socket. The kernel now applies its Darwin datagram send behavior to `write` and `writev` too. A one-variable comparison in that earlier configuration passed the timezone step. The ARM64 file descriptor tests also cover queue saturation and ordinary pipes.

The final reference used a partial private firmware installation and Apple's original launch configuration and matching signature. Unsupported sandbox and launch policy queries are rejected. The kernel reports no unverified signing status or dyld policy exceptions. Implementing a trustworthy source of process container policy is a prerequisite for progressing past the current failure. Later acceptance requires a fresh Home Screen signal and a visible, responsive display on a physical Mate X6.

For source identities and build inputs see [Android host components](HOST-NOTICES.md) and [Linux guest components](GUEST-SOURCES.md). The repository stores integration source and input digests. It contains no Apple firmware.
