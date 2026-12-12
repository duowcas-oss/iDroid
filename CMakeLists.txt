# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)
project(idroid LANGUAGES CXX ASM)

# Android arm64 only: configure with the NDK toolchain (scripts/build.sh).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_options(-Wall -Wextra -Wno-unused-parameter -fno-exceptions -fno-rtti
                    -fno-stack-protector -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0)

add_executable(ikernel
  kernel/main.cpp
  kernel/log.cpp
  kernel/darwin.cpp
  kernel/vm.cpp
  kernel/loader.cpp
  kernel/commpage.cpp
  kernel/cpu.cpp
  kernel/path.cpp
  kernel/identity.cpp
  kernel/signals.cpp
  kernel/isa_compat.cpp
  kernel/pacga_probe.cpp
  kernel/pacga_sites.cpp
  kernel/entry.S
  kernel/trap.cpp
  kernel/bsd.cpp
  kernel/bsd_fd.cpp
  kernel/bsd_sysctl.cpp
  kernel/bsd_proc.cpp
  kernel/bsd_fs.cpp
  kernel/bsd_net.cpp
  kernel/bsd_misc.cpp
  kernel/codesign.cpp
  kernel/mach.cpp
  kernel/mig.cpp
  kernel/ipc.cpp
  kernel/iosurface.cpp
  kernel/gpu.cpp
  kernel/shm.cpp
  kernel/proc.cpp
  kernel/memobj.cpp
  kernel/iokit.cpp
  kernel/battery.cpp
  kernel/hostlink.cpp
  kernel/threads.cpp
  kernel/kevent.cpp
)
target_include_directories(ikernel PRIVATE kernel)
target_link_options(ikernel PRIVATE -static)

# Optional regression executable linked against the same BSD dispatch and VM.
# --wrap=main selects the test entry point at link time.
get_target_property(ikernel_sources ikernel SOURCES)
add_executable(macpolicytest EXCLUDE_FROM_ALL tests/host/macpolicytest.cpp ${ikernel_sources})
target_include_directories(macpolicytest PRIVATE kernel)
target_link_options(macpolicytest PRIVATE -static -Wl,--wrap=main)

add_executable(fsrenametest EXCLUDE_FROM_ALL tests/host/fsrenametest.cpp ${ikernel_sources})
target_include_directories(fsrenametest PRIVATE kernel)
target_link_options(fsrenametest PRIVATE -static -Wl,--wrap=main)

add_executable(forkmanagertest EXCLUDE_FROM_ALL tests/host/forkmanagertest.cpp ${ikernel_sources})
target_include_directories(forkmanagertest PRIVATE kernel)
target_link_options(forkmanagertest PRIVATE -static -Wl,--wrap=main -Wl,--wrap=idroid_enter_guest_regs)

add_executable(cputest EXCLUDE_FROM_ALL tests/host/cputest.cpp ${ikernel_sources})
target_include_directories(cputest PRIVATE kernel)
target_link_options(cputest PRIVATE -static -Wl,--wrap=main)

add_executable(pacgacachetest EXCLUDE_FROM_ALL tests/host/pacgacachetest.cpp ${ikernel_sources})
target_include_directories(pacgacachetest PRIVATE kernel)
target_link_options(pacgacachetest PRIVATE -static -Wl,--wrap=main)
