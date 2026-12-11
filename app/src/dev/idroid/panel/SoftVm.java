// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.UUID;

/** One opted-in Mate X6 phone VM. All state-changing calls are serialized by Kernel. */
final class SoftVm {
    private static final String EXE = "libpanelqemu.so";
    private static final long START_MS = 5000, STOP_MS = 5000;
    private final File pidfile, exe;
    private final SharedPreferences prefs;
    private final String token;
    final int port;
    private int pid;
    private long ticks;

    private SoftVm(Context c) throws IOException {
        prefs = prefs(c);
        token = prefs.getString("session", "");
        if (!token.matches("[a-f0-9-]{36}")) throw new IOException("Invalid software CPU session");
        pidfile = new File(dir(c), token + ".pid");
        exe = new File(prefs.getString("executable", ""));
        if (!exe.isAbsolute() || !EXE.equals(exe.getName())) throw new IOException("Invalid software CPU executable");
        pid = prefs.getInt("pid", 0);
        ticks = prefs.getLong("ticks", 0);
        port = prefs.getInt("port", 0);
        if (port <= 0 || port > 65534) throw new IOException("Invalid software CPU panel port");
    }

    static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("mate-x6-software-cpu", Context.MODE_PRIVATE);
    }

    private static boolean model(Context c) {
        return "HUAWEI".equalsIgnoreCase(Build.MANUFACTURER) && "ICL-AL20".equals(Build.MODEL)
                && Device.current(c) == Device.PHONE && "24B156".equals(Device.PHONE.build);
    }

    static boolean selected(Context c) {
        return model(c) && prefs(c).getBoolean("enabled", false);
    }

    static boolean available(Context c) {
        if (!model(c) || !executable(c).canExecute()) return false;
        try {
            String[] names = c.getAssets().list("softvm");
            return names != null && Arrays.asList(names).containsAll(Arrays.asList("linux", "initrd.gz", "SHA256SUMS"));
        } catch (IOException e) {
            return false;
        }
    }

    private static File executable(Context c) {
        return new File(c.getApplicationInfo().nativeLibraryDir, EXE);
    }

    private static File dir(Context c) throws IOException {
        File dir = new File(c.getNoBackupFilesDir().getCanonicalFile(), "softvm");
        if ((!dir.mkdir() && !dir.isDirectory()) || !dir.equals(dir.getCanonicalFile()))
            throw new IOException("Cannot open private software CPU directory");
        return dir;
    }

    private static File export(File home, String name) throws IOException {
        File dir = new File(home, name);
        if (!dir.equals(dir.getCanonicalFile()) || !dir.isDirectory())
            throw new IOException("Missing firmware directory: " + name);
        return dir;
    }

    // Keep the native log available for its existing crash/CPU routing when returning
    // from software mode. Writes to ikernel.log while opted in come only from the VM.
    static void changeMode(Context c, boolean enabled) throws IOException {
        SharedPreferences prefs = prefs(c);
        if (prefs.getBoolean("enabled", false) == enabled) return;
        File home = c.getFilesDir(), backup = new File(dir(c), "native-boot.log");
        File log = new File(home, "ikernel.log");
        if (enabled) {
            copyLog(log, backup);
        } else {
            copyLog(log, new File(home, "ikernel-software-boot.log"));
            copyLog(backup, log);
            HomeReady.forget(c);
            if (HomeReady.isSince(c, 0)) throw new IOException("Cannot clear the software boot's Home Screen marker");
        }
        if (!prefs.edit().putBoolean("enabled", enabled).commit()) throw new IOException("Cannot save CPU mode");
    }

    private static void copyLog(File from, File to) throws IOException {
        File staging = File.createTempFile("boot-log-", ".part", to.getParentFile());
        try {
            if (from.isFile()) Files.copy(from.toPath(), staging.toPath(), StandardCopyOption.REPLACE_EXISTING);
            Files.move(staging.toPath(), to.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } finally {
            Files.deleteIfExists(staging.toPath());
        }
    }

    // Android may hide another app's /proc entry entirely. Only inspect executable links
    // for visible entries owned by our UID; a failure on a known session PID stays an error.
    private static boolean ownedEntry(File entry) throws IOException {
        try { return Os.stat(entry.getPath()).st_uid == android.os.Process.myUid(); }
        catch (ErrnoException e) {
            if (e.errno == OsConstants.ENOENT || e.errno == OsConstants.ESRCH
                    || e.errno == OsConstants.EACCES || e.errno == OsConstants.EPERM) return false;
            throw new IOException("Cannot inspect process owner", e);
        }
    }

    static boolean nativeRunning() throws IOException {
        File[] entries = new File("/proc").listFiles();
        if (entries == null) throw new IOException("Cannot inspect native firmware processes");
        for (File entry : entries) {
            String name = entry.getName();
            if (name.isEmpty() || !Character.isDigit(name.charAt(0))) continue;
            try {
                if (!ownedEntry(entry)) continue;
                String actual = Os.readlink(new File(entry, "exe").getPath());
                if (actual.endsWith("/libikernel.so") || actual.endsWith("/libikernel.so (deleted)")) {
                    return true;
                }
            } catch (ErrnoException e) {
                if (e.errno != OsConstants.ENOENT && e.errno != OsConstants.ESRCH)
                    throw new IOException("Cannot verify native firmware shutdown", e);
            }
        }
        return false;
    }

    static boolean waitForNativeExit() throws IOException {
        long deadline = SystemClock.elapsedRealtime() + STOP_MS;
        do {
            if (!nativeRunning()) return true;
            SystemClock.sleep(60);
        } while (SystemClock.elapsedRealtime() < deadline);
        return false;
    }

    static SoftVm launch(Context c, int port) throws IOException {
        if (!available(c)) throw new IOException("Missing software CPU components");
        File home = c.getFilesDir().getCanonicalFile(), work = dir(c);
        File root = export(home, "root"), disks = export(home, "disks");
        SoftVmAssets images = SoftVmAssets.prepare(c, work);
        File executable = executable(c).getCanonicalFile();
        GuestFiles.install(c, root);
        HomeReady.forget(c);
        if (HomeReady.isSince(c, 0)) throw new IOException("Cannot clear the previous Home Screen marker");
        // The session is durable before spawning. Its unique pidfile identifies this launch even
        // if Android kills the activity process between fork and publishing the child's start time.
        if (!prefs(c).edit().putString("session", UUID.randomUUID().toString())
                .putString("executable", executable.getPath()).putInt("port", port)
                .remove("pid").remove("ticks").commit()) throw new IOException("Cannot record software CPU session");
        SoftVm vm = new SoftVm(c);
        ProcessBuilder builder = new ProcessBuilder(vm.command(root, disks, images, work)).directory(home)
                .redirectErrorStream(true).redirectOutput(new File(home, "ikernel.log"));
        builder.environment().put("LD_LIBRARY_PATH", c.getApplicationInfo().nativeLibraryDir);
        Process child = null;
        try {
            child = builder.start();
            long deadline = SystemClock.elapsedRealtime() + START_MS;
            do {
                if (vm.claim()) return vm;
                if (!child.isAlive()) {
                    String reason = Kernel.softwareReason(new File(home, "ikernel.log"));
                    throw new IOException(reason != null ? reason : "Software CPU exited with status " + child.exitValue());
                }
                SystemClock.sleep(50);
            } while (SystemClock.elapsedRealtime() < deadline);
            throw new IOException("Cannot identify the software CPU process");
        } catch (IOException | RuntimeException e) {
            if (child != null && child.isAlive()) {
                child.destroy();
                long deadline = SystemClock.elapsedRealtime() + STOP_MS;
                while (child.isAlive() && SystemClock.elapsedRealtime() < deadline) SystemClock.sleep(50);
                if (child.isAlive()) throw new IOException("Software CPU is still stopping", e);
            }
            vm.forget();
            throw e;
        }
    }

    private List<String> command(File root, File disks, SoftVmAssets images, File work) {
        List<String> args = new ArrayList<>();
        Collections.addAll(args, exe.getPath(), "-name", "idroid-" + token, "-pidfile", pidfile.getPath(),
                "-M", "virt", "-cpu", "max", "-accel", "tcg", "-smp", "2", "-m", "2048",
                "-nodefaults", "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
                "-L", work.getPath(), "-kernel", images.linux.getPath(), "-initrd", images.initrd.getPath(),
                "-append", "console=ttyAMA0 rdinit=/init loglevel=4 panic=1");
        mount(args, root, "root", "panelguest");
        mount(args, disks, "disks", "paneldisks");
        Collections.addAll(args, "-netdev", "user,id=panelnet,restrict=on,hostfwd=tcp:127.0.0.1:" + port
                + "-10.0.2.15:24681,hostfwd=tcp:127.0.0.1:" + (port + 1) + "-10.0.2.15:24682",
                "-device", "virtio-net-device,netdev=panelnet");
        return args;
    }

    private static void mount(List<String> args, File path, String id, String tag) {
        Collections.addAll(args, "-fsdev", "local,id=" + id + ",path=" + path.getPath().replace(",", ",,")
                + ",security_model=none", "-device", "virtio-9p-device,fsdev=" + id + ",mount_tag=" + tag);
    }

    private static String readProc(File file) throws IOException {
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    }

    // /proc/PID/stat's second field can contain spaces and ')'. Field 22 is starttime since boot.
    static long startTicks(String stat) throws IOException {
        int end = stat.lastIndexOf(')');
        if (end < 0) throw new IOException("Invalid process stat");
        String[] fields = stat.substring(end + 1).trim().split("\\s+");
        if (fields.length < 20) throw new IOException("Incomplete process stat");
        if ("Z".equals(fields[0]) || "X".equals(fields[0])) return 0;
        try { return Long.parseLong(fields[19]); }
        catch (NumberFormatException e) { throw new IOException("Invalid process start time", e); }
    }

    private long identity(int candidate, boolean verifyCommand) throws IOException {
        if (candidate <= 0) return 0;
        File proc = new File("/proc", Integer.toString(candidate));
        try {
            if (Os.stat(proc.getPath()).st_uid != android.os.Process.myUid()) return 0;
            long start = startTicks(readProc(new File(proc, "stat")));
            if (start == 0 || (ticks != 0 && ticks != start)) return 0;
            String actual = Os.readlink(new File(proc, "exe").getPath());
            if (!actual.equals(exe.getPath()) && !actual.equals(exe.getPath() + " (deleted)")) return 0;
            if (verifyCommand) {
                String cmd = readProc(new File(proc, "cmdline"));
                if (!cmd.contains("\0-pidfile\0" + pidfile.getPath() + "\0")
                        || !cmd.contains("\0-name\0idroid-" + token + "\0")) return 0;
            }
            return start;
        } catch (NoSuchFileException e) {
            return 0;
        } catch (ErrnoException e) {
            if (e.errno == OsConstants.ENOENT || e.errno == OsConstants.ESRCH) return 0;
            throw new IOException("Cannot validate software CPU pid " + candidate, e);
        }
    }

    boolean alive() throws IOException {
        return pid > 0 && identity(pid, false) != 0;
    }

    private boolean claim() throws IOException {
        if (!pidfile.isFile()) return false;
        int candidate;
        try { candidate = Integer.parseInt(readProc(pidfile).trim()); }
        catch (NumberFormatException | NoSuchFileException ignored) { return false; }
        long start = identity(candidate, true);
        if (start == 0) return false;
        if (!prefs.edit().putInt("pid", candidate).putLong("ticks", start).commit())
            throw new IOException("Cannot record software CPU identity");
        pid = candidate;
        ticks = start;
        return true;
    }

    static SoftVm recover(Context c) throws IOException {
        if (!prefs(c).contains("session")) return null;
        SoftVm vm = new SoftVm(c);
        if (vm.pid > 0) {
            if (vm.alive()) return vm;
        } else {
            long deadline = SystemClock.elapsedRealtime() + START_MS;
            do {
                if (vm.claim()) return vm;
                SystemClock.sleep(50);
            } while (SystemClock.elapsedRealtime() < deadline);
            // A child might still be loading its native libraries before writing its pidfile.
            // Reattach by the exact executable and both session-specific arguments in that case.
            File[] entries = new File("/proc").listFiles();
            if (entries == null) throw new IOException("Cannot inspect software CPU session");
            for (File entry : entries) {
                int candidate;
                try { candidate = Integer.parseInt(entry.getName()); }
                catch (NumberFormatException ignored) { continue; }
                if (!ownedEntry(entry)) continue;
                long start = vm.identity(candidate, true);
                if (start != 0) {
                    if (!vm.prefs.edit().putInt("pid", candidate).putLong("ticks", start).commit())
                        throw new IOException("Cannot recover software CPU identity");
                    vm.pid = candidate;
                    vm.ticks = start;
                    return vm;
                }
            }
        }
        vm.forget();
        return null;
    }

    void stop() throws IOException {
        if (alive()) {
            try { Os.kill(pid, OsConstants.SIGTERM); }
            catch (ErrnoException e) {
                if (e.errno != OsConstants.ESRCH) throw new IOException("Cannot stop software CPU", e);
            }
            long deadline = SystemClock.elapsedRealtime() + STOP_MS;
            while (alive() && SystemClock.elapsedRealtime() < deadline) SystemClock.sleep(50);
            if (alive()) throw new IOException("Software CPU is still stopping");
        }
        forget();
    }

    private void forget() throws IOException {
        if (!prefs.edit().remove("session").remove("pid").remove("ticks").remove("executable").remove("port").commit())
            throw new IOException("Cannot clear stopped software CPU session");
        Files.deleteIfExists(pidfile.toPath());
    }
}
