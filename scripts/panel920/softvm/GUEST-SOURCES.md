# Software CPU guest

The Android app supplies QEMU and its Linux kernel, initramfs and user-mode network. Linux runs the same iDroid ikernel binary from this source tree. The phone's already installed Apple firmware stays on the phone.

## Build

From the repository root on a Linux build machine with Python 3, Android NDK r29 and squashfs-tools installed, run:

```sh
scripts/panel920/softvm/build-guest.py --ndk "$ANDROID_NDK" \
    --ikernel build/android/ikernel --out build/panel920-softvm
```

The builder uses the little-endian ARM64 static ikernel produced by the Android build. It emits `linux` (uncompressed arm64 Linux Image), `initrd.gz` and `SHA256SUMS`. By default it caches verified inputs under `build/alpine-3.22.8`; `--cache` selects another directory. The initramfs contains a custom PID 1, ikernel, eight kernel modules and their notices. It uses direct Linux system interfaces and has no shell or BusyBox dependency.

## Sources and notices

* Linux and modules are Alpine Linux 3.22.8, arm64 virtual kernel 6.12.115-0-virt. The kernel and modloop come from the [versioned Alpine netboot release](https://dl-cdn.alpinelinux.org/alpine/v3.22/releases/aarch64/netboot-3.22.8/). Their SHA-256 digests are pinned in the builder.
* The [Alpine build scripts, patches and kernel configuration](https://github.com/alpinelinux/aports/tree/dd94d896d312c363b34d0f13970fde25def57bb1/main/linux-lts) specify upstream Linux 6.12 plus the 6.12.115 patch, the aarch64 virtual configuration and all source SHA-512 digests. To assemble these exact source inputs and build recipes for distribution with a binary, run `python3 scripts/panel920/softvm/kernel-sources.py <destination.tar>`.
* Linux licensing notices and the syscall exception are in `licenses/`. The guest init is this directory's `init.c`, licensed GPL-3.0-or-later. The matching iDroid source and build scripts are in this repository. The builder includes the Android NDK's `NOTICE` and `NOTICE.toolchain` in the initramfs for the statically linked runtime components. Distribution of the external Android QEMU executable and libraries also requires their own sources and notices.

## Boot contract

Use QEMU's arm64 `virt` machine, TCG and `-cpu max`. Supply the generated assets with `-kernel` and `-initrd`, and pass `console=ttyAMA0 rdinit=/init loglevel=4 panic=1` and `-no-reboot`. Two virtio-mmio 9p devices export Android's prepared `files/root` and `files/disks` directories with tags `panelguest` and `paneldisks`, respectively. Use the QEMU local filesystem backend with `security_model=none`; the Android process's own UID and filesystem permissions govern its access. The guest mounts the exports as siblings and runs ikernel as the owner of the prepared root, with separate private scratch. Run only one iDroid backend against that installation at once.

The virtio-mmio network uses TCP port 24681 for framebuffer, input and controls, and 24682 for PCM audio, on guest address 10.0.2.15/24. Forward the app's chosen two host ports on Android loopback to those two guest ports. The Linux gateway is 10.0.2.2. The VM uses software graphics. Android-specific Unix-socket peripherals need separate bridges if offered. On an ordinary guest termination PID 1 writes the outcome to the serial console, synchronizes pending writes and powers the VM off.
