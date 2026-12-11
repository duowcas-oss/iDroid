// SPDX-License-Identifier: GPL-3.0-or-later
// PID 1 of the optional QEMU Linux guest. The emulator process exports only the
// prepared phone filesystem and its sibling disk images from the Android app.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/if.h>
#include <linux/route.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void power_off(void) {
    sync();
    reboot(RB_POWER_OFF);
    // Linux terminates init only on actual shutdown. A failure must be visible
    // to the QEMU supervisor (-no-reboot, panic=1).
    _exit(125);
}

static void failed(const char *what) {
    fprintf(stderr, "panel920-vm: %s: %s\n", what, strerror(errno));
    power_off();
}

static void load_module(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) failed(path);
    if (syscall(__NR_finit_module, fd, "", 0) < 0 && errno != EEXIST) failed(path);
    close(fd);
}

static struct sockaddr ipv4(const char *address) {
    struct sockaddr_in value = {.sin_family = AF_INET};
    inet_pton(AF_INET, address, &value.sin_addr);
    struct sockaddr result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

static void interface(int fd, const char *name, const char *address, const char *mask) {
    struct ifreq request = {};
    snprintf(request.ifr_name, sizeof(request.ifr_name), "%s", name);
    request.ifr_addr = ipv4(address);
    if (ioctl(fd, SIOCSIFADDR, &request) < 0) failed(name);
    request.ifr_netmask = ipv4(mask);
    if (ioctl(fd, SIOCSIFNETMASK, &request) < 0) failed(name);
    if (ioctl(fd, SIOCGIFFLAGS, &request) < 0) failed(name);
    request.ifr_flags |= IFF_UP;
    if (ioctl(fd, SIOCSIFFLAGS, &request) < 0) failed(name);
}

static void configure_network(void) {
    // The QEMU user network supplies its default gateway and forwards the app's
    // loopback panel/audio ports to 10.0.2.15:24681 and :24682.
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) failed("network configuration socket");
    interface(fd, "lo", "127.0.0.1", "255.0.0.0");
    interface(fd, "eth0", "10.0.2.15", "255.255.255.0");
    struct rtentry route = {};
    route.rt_dst = ipv4("0.0.0.0");
    route.rt_genmask = ipv4("0.0.0.0");
    route.rt_gateway = ipv4("10.0.2.2");
    route.rt_flags = RTF_UP | RTF_GATEWAY;
    if (ioctl(fd, SIOCADDRT, &route) < 0) failed("default route");
    close(fd);
}

static void mount_share(const char *tag, const char *dir) {
    if (mount(tag, dir, "9p", MS_NOSUID | MS_NODEV,
              "trans=virtio,version=9p2000.L,msize=262144,cache=mmap") < 0) failed(dir);
}

static void child_failed(const char *what) {
    fprintf(stderr, "panel920-vm: %s: %s\n", what, strerror(errno));
    _exit(126);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    puts("panel920-vm: Linux guest started; preparing firmware");
    if (mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755") < 0) failed("/dev");
    if (mkdir("/dev/pts", 0755) < 0 && errno != EEXIST) failed("/dev/pts");
    if (mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC,
              "mode=0620,ptmxmode=0666") < 0) failed("/dev/pts");
    if (mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) < 0) failed("/proc");
    if (mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) < 0) failed("/sys");
    const char *modules[] = {"/virtio_mmio.ko", "/netfs.ko", "/9pnet.ko", "/9pnet_virtio.ko",
                             "/9p.ko", "/failover.ko", "/net_failover.ko", "/virtio_net.ko"};
    for (size_t i = 0; i < sizeof(modules) / sizeof(modules[0]); ++i) load_module(modules[i]);
    configure_network();
    mount_share("panelguest", "/panel/root");
    mount_share("paneldisks", "/panel/disks");
    struct stat root;
    if (stat("/panel/root", &root) < 0) failed("firmware owner");
    if (root.st_uid == 0 || root.st_gid == 0) {
        fprintf(stderr, "panel920-vm: firmware must belong to the Android application\n");
        power_off();
    }
    if (mount("tmpfs", "/panel/state", "tmpfs", MS_NODEV | MS_NOSUID, "mode=0700") < 0)
        failed("private scratch");
    if (chown("/panel/state", root.st_uid, root.st_gid) < 0 ||
        chown("/panel", root.st_uid, root.st_gid) < 0) failed("scratch ownership");

    pid_t leader = fork();
    if (leader < 0) failed("start ikernel");
    if (leader == 0) {
        if (setgroups(0, NULL) < 0 || setgid(root.st_gid) < 0 || setuid(root.st_uid) < 0)
            child_failed("switch to firmware owner");
        if (chdir("/panel/state") < 0) child_failed("enter private scratch");
        if (access("/panel/root/sbin/launchd", R_OK) != 0) child_failed("read installed /sbin/launchd");
        if (setenv("IDROID_PANEL_BIND", "10.0.2.15", 1) < 0) child_failed("display configuration");
        char *const args[] = {"/ikernel", "--root", "/panel/root", "--scratch", "/panel/state",
                              "--panel-port", "24681",
                              "-e", "OBJC_DISABLE_PREOPTIMIZED_CACHES=YES",
                              "--guest-env", "OBJC_DISABLE_PREOPTIMIZED_CACHES=YES",
                              "--guest-env", "CA_DISABLE_ASYNCHRONOUS=1", "/sbin/launchd", NULL};
        puts("panel920-vm: starting iOS /sbin/launchd with software graphics");
        execv(args[0], args);
        child_failed("exec ikernel");
    }
    // Linux init also reaps orphaned service processes. Preserve the startup
    // process's real outcome in the Android serial log before exiting the VM.
    int status = 0;
    for (;;) {
        pid_t pid = waitpid(-1, &status, 0);
        if (pid == leader) break;
        if (pid < 0 && errno != EINTR) failed("wait for iOS");
    }
    if (WIFEXITED(status)) printf("panel920-vm: iOS startup exited with status %d\n", WEXITSTATUS(status));
    if (WIFSIGNALED(status)) printf("panel920-vm: iOS startup ended on signal %d\n", WTERMSIG(status));
    power_off();
}
