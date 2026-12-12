// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Socket;

/**
 * iOS on this device: ikernel (the native library libikernel.so of this package, an
 * executable) running the firmware in the app's data directory, launchd first. Its
 * processes are children of the app's process and share its identity and sandbox. So is
 * the GPU's host (Gpu), started before them where the device has a GPU for it.
 */
final class Kernel {
    private static final String TAG = "iDroid";
    private static final long PANEL_GONE_MS = 5000;  // for a killed system's panel link to close
    /**
     * The port of the running system's panel link; the speaker's is the one after it.
     * PanelLink.PORT, unless another program had that pair when the system was booted (#114).
     */
    static volatile int panelPort = PanelLink.PORT;
    private static Process process;  // the first ikernel process (launchd), if this app process started it
    private static volatile SoftVm vm;
    private static volatile String vmError;
    private static Context application;
    private static volatile int generation;  // one more for each boot, to tell a watcher its boot is gone
    private static final Object bootLock = new Object();  // a boot beginning and a watcher reporting do not cross

    enum State { NO_FIRMWARE, RUNNING, FAILED }

    private Kernel() { }

    /** The directory of the device the app is now (Device): files/ for the phone. */
    static File home(Context c) {
        return Device.current(c).home(c);
    }

    /** Is the firmware's root file system in place (scripts/demo.sh puts it there)? */
    static boolean hasFirmware(Context c) {
        return new File(home(c), "root/sbin/launchd").exists();
    }

    /** Boots iOS unless it is running already (from this or an earlier app process). */
    static synchronized State boot(Context c) {
        application = c.getApplicationContext();
        vmError = null;
        try {
            SoftVmRequest request = SoftVmRequest.take(c);
            if (request != null) return usbBoot(c, request);
            boolean software = SoftVm.selected(c);
            boolean unattended = software && vm == null && SoftVm.prefs(c).contains("session");
            vm = SoftVm.recover(c);
            if (vm != null) {
                if (software) {
                    panelPort = vm.port;
                    return State.RUNNING;
                }
                vm.stop();
                vm = null;
            }
            if (unattended && vm == null && !HomeReady.isSince(c, 0)) {
                // A VM that exited while Android had killed the UI gets its own failure screen.
                // A later open can start it again after the user has seen this attempt's result.
                vmError = softwareReason(new File(home(c), "ikernel.log"));
                if (vmError == null) vmError = c.getString(R.string.soft_cpu_ended);
                return State.FAILED;
            }
            if (!hasFirmware(c)) return State.NO_FIRMWARE;
            if (software) return bootSoftware(c, true);
        } catch (IOException | RuntimeException e) {
            vmError = e.getMessage();
            Log.e(TAG, "Software CPU startup failed", e);
            return State.FAILED;
        }
        if (process != null && process.isAlive()) return State.RUNNING;
        if (CfWorkload.pendingProcess()) return State.FAILED;
        panelPort = savedPort(c);  // of a system an earlier app process booted
        if (panelAnswers()) return State.RUNNING;
        synchronized (bootLock) {
            killAll();  // what is left of a boot that no longer serves the panel
            ++generation;  // a watcher of the last boot's end belongs to that one, not this
        }
        File home = home(c);
        java.util.List<String> extra = lines(new File(home, "ikernel.args"));
        Integer override = overridePort(extra);
        int port = override != null ? override : freePorts();
        String ikernel = c.getApplicationInfo().nativeLibraryDir + "/libikernel.so";
        boolean phone = Device.current(c) == Device.PHONE;
        java.util.List<String> program = lines(new File(home, "ikernel.run"));
        boolean ordinary = phone && Device.PHONE.build.equals("24B156") && program.isEmpty() && extra.isEmpty();
        MateX6Boot trial = MateX6Boot.plan(c, home, ordinary);
        int cpu = -1;
        if (ordinary && trial == null) {
            cpu = qualifiedCpu(c, home, ikernel);
            if (cpu == -2) return State.FAILED;
        }
        HomeReady.forget(c);  // the new system says again when its Home Screen is up
        if (trial != null && HomeReady.isSince(c, 0)) trial = null;  // do not validate against a stale marker
        java.util.List<String> cmd = new java.util.ArrayList<>();
        cmd.add(ikernel);
        if (trial != null && trial.cpu.equals("first")) cmd.add("--try-single-cpu");
        else if (trial != null) java.util.Collections.addAll(cmd, "--single-cpu", trial.cpu);
        else if (cpu >= 0) java.util.Collections.addAll(cmd, "--single-cpu", Integer.toString(cpu));
        cmd.add("--root");
        cmd.add(new File(home, "root").getPath());
        cmd.add("--battery-socket");
        cmd.add(BatteryLink.socketPath(c).getPath());
        GuestFiles.install(c, new File(home, "root"));  // the speaker's driver, the app installer, an 8-bit framebuffer
        // Hardware rendering, where the GPU's host starts.
        java.util.List<String> gpu = Gpu.start(c, home);
        cmd.addAll(gpu);
        if (phone && gpu.isEmpty()) {
            // Drawn on the CPU, going Home from an app can abort backboardd ("found !=
            // slist->end ()", push_surface, ogl-context.cpp, under
            // CA::OGL::AsynchronousNode::retain_surface), and SpringBoard starts again. It
            // depends on timing: a Pixel 6 whose shared cache traps on few PAC instructions
            // aborts every time, the same phone kept busy does not. Without Core Animation's
            // asynchronous layers the path is not taken. Like the GPU's options this is a
            // --guest-env: one of ikernel's 16, not given to the programs --only leaves out,
            // and replaced by a later one of the same name in ikernel.args.
            cmd.add("--guest-env");
            cmd.add("CA_DISABLE_ASYNCHRONOUS=1");
        }
        if (override == null && port != PanelLink.PORT) {
            cmd.add("--panel-port");
            cmd.add(String.valueOf(port));
        }
        if (phone && (program.isEmpty() || program.get(0).equals("/sbin/launchd"))
                && useDynamicMethodCache(c, home)) {
            // -e reaches the initial launchd. --guest-env reaches later spawn/exec calls.
            String option = "OBJC_DISABLE_PREOPTIMIZED_CACHES=YES";
            if (!setsEnv(extra, "-e", "OBJC_DISABLE_PREOPTIMIZED_CACHES="))
                java.util.Collections.addAll(cmd, "-e", option);
            if (!setsEnv(extra, "--guest-env", "OBJC_DISABLE_PREOPTIMIZED_CACHES="))
                java.util.Collections.addAll(cmd, "--guest-env", option);
            Log.i(TAG, "selecting dynamic Objective-C method caches after the 24B156 startup failure");
        }
        cmd.addAll(extra);
        if (program.isEmpty()) cmd.add("/sbin/launchd"); else cmd.addAll(program);
        try {
            File log = new File(home, "ikernel.log");
            ProcessBuilder builder = new ProcessBuilder(cmd).directory(home).redirectErrorStream(true);
            if (trial != null) {
                trial.startLog(log);
                builder.redirectOutput(ProcessBuilder.Redirect.appendTo(log));
            } else {
                builder.redirectOutput(log);
            }
            process = builder.start();
            panelPort = port;
            savePort(c, port);
            Log.i(TAG, "booted: " + ikernel);
            return State.RUNNING;
        } catch (IOException e) {
            Log.e(TAG, "cannot start ikernel", e);
            return State.FAILED;
        }
    }

    static synchronized void setupRequest(Context c) {
        try {
            SoftVmRequest request = SoftVmRequest.take(c);
            if (request != null) request.finish(request.rejected != null ? request.rejected : "no-firmware");
        } catch (IOException e) { Log.w(TAG, "Cannot record software CPU test request", e); }
    }

    private static State usbBoot(Context c, SoftVmRequest request) throws IOException {
        if (request.rejected != null) {
            request.finish(request.rejected);
            vmError = "Software CPU test: " + request.rejected;
            return State.FAILED;
        }
        String status;
        State state = State.FAILED;
        try {
            SoftVm running = SoftVm.recover(c);
            panelPort = savedPort(c);
            if (running != null) {
                vm = running;
                panelPort = vm.port;
                status = "busy";  // this request did not start the VM
                state = State.RUNNING;
            } else if ((process != null && process.isAlive()) || SoftVm.nativeRunning() || panelAnswers()) {
                status = "busy";
                state = State.RUNNING;  // a slow recovered native boot may not serve the panel yet
            } else if (CfWorkload.pendingProcess()) {
                status = "busy";
            } else if (!SoftVm.available(c)) {
                status = "ineligible";
            } else if (!hasFirmware(c)) {
                status = "no-firmware";
                state = State.NO_FIRMWARE;
            } else if (!lines(new File(home(c), "ikernel.args")).isEmpty()
                    || !lines(new File(home(c), "ikernel.run")).isEmpty()) {
                status = "custom-boot";
            } else {
                status = SoftVm.selected(c) ? "already-enabled" : "enabled";
                SoftVm.changeMode(c, true);
                state = bootSoftware(c, false);
            }
        } catch (IOException | RuntimeException e) {
            status = "failed";
            vmError = e.getMessage();
            Log.w(TAG, "Software CPU test request failed", e);
        }
        request.finish(status);
        if (state == State.FAILED && vmError == null) vmError = "Software CPU test: " + status;
        return state;
    }

    private static State bootSoftware(Context c, boolean cleanNative) throws IOException {
        if (CfWorkload.pendingProcess()) throw new IOException("A native workload is still running");
        if (!lines(new File(home(c), "ikernel.args")).isEmpty() || !lines(new File(home(c), "ikernel.run")).isEmpty())
            throw new IOException("Software CPU requires the standard firmware boot arguments");
        synchronized (bootLock) {
            ++generation;
            if (cleanNative) killAll();
            if (!SoftVm.waitForNativeExit()) throw new IOException("The native firmware is still stopping");
            process = null;
            int port = freePorts();
            vm = SoftVm.launch(c, port);
            panelPort = vm.port;
            savePort(c, port);
        }
        return State.RUNNING;
    }

    static String startError() { return vmError; }

    static boolean softwareBoot() {
        return vm != null;
    }

    /** Switches execution modes only after the previous owner of the firmware has exited. */
    static synchronized boolean softwareCpu(Context c, boolean on) {
        if (on && !SoftVm.available(c)) return false;
        synchronized (bootLock) {
            ++generation;
            try {
                stopSoftVm(c);
                if (CfWorkload.pendingProcess()) throw new IOException("Native workload is still running");
                killAll();
                if (!SoftVm.waitForNativeExit()) throw new IOException("Native firmware is still stopping");
                process = null;
                SoftVm.changeMode(c, on);
                return true;
            } catch (IOException | RuntimeException e) {
                Log.e(TAG, "Cannot change software CPU mode", e);
                return false;
            }
        }
    }

    private static void stopSoftVm(Context c) throws IOException {
        SoftVm running = SoftVm.recover(c);
        if (running != null) running.stop();
        vm = null;
    }

    /**
     * Whether the system now running is the one this app process started: boot did not find
     * one already (another app process's, which outlives this one's watching).
     */
    static boolean started() {
        return vm != null || process != null;
    }

    /** The boot this is: a watcher reports only while its own is still the latest. */
    static int generation() {
        return generation;
    }

    /** Reports on a boot that ended, unless a later one has begun meanwhile. */
    static void report(int boot, Runnable report) {
        synchronized (bootLock) {  // a boot cannot begin between the check and the report
            if (boot == generation) report.run();
        }
    }

    /**
     * Whether the system this app process started has ended: its first process, the one that
     * runs launchd. False while it runs, and when this process did not start it (a system
     * booted earlier, by another app process, still runs: boot found its panel).
     */
    static boolean ended() {
        SoftVm running = vm;
        if (running != null) {
            try { return !running.alive(); }
            catch (IOException e) { Log.w(TAG, "Cannot inspect software CPU process", e); return false; }
        }
        Process p = process;  // one read: a device switch clears the field meanwhile
        return p != null && !p.isAlive();
    }

    /**
     * The last word the log has on why a boot ended: the guest process that trapped or was
     * signalled (ikernel writes "guest breakpoint", or launchd "exits, status"), a panic, an
     * abort. Null when the end of the log says nothing of the kind. Only the end: a boot that
     * fails writes the reason last, and the log of a long run is large (64 KiB read).
     */
    static String why(Context c) {
        if (vmError != null) return vmError;
        File log = new File(home(c), "ikernel.log");
        if (vm != null) return softwareReason(log);
        try {
            String[] lines = logTail(log).split("\n");
            String recent = null;
            for (int i = lines.length - 1; i >= 0; i--) {
                String line = lines[i].trim();
                if (line.isEmpty()) continue;
                if (!(line.contains("guest breakpoint") || line.contains("exits, status")
                        || line.contains("panic") || line.contains("abort")))
                    continue;
                // The system's own end is launchd's: a daemon that aborted and was started again
                // before it says nothing of why this boot stopped.
                if (line.equals("ikernel: pid 1 (/sbin/launchd) exits, status 0x6")) {
                    for (String detail : lines) {
                        if (detail.startsWith("ikernel: abort_with_payload (pid 1 /sbin/launchd)")
                                && detail.contains("sandbox_get_container_expected() failed"))
                            return c.getString(R.string.container_policy_failed);
                    }
                    File results = new File(home(c), "cf-workload.log");
                    if (results.isFile() && uiServicesFailed(logTail(log, 1024 * 1024))) {
                        if (MateX6Boot.usedSoftwarePacga(log)) return c.getString(R.string.cf_pacga_failed);
                        if (!HomeReady.isSince(c, 0) && MateX6Boot.isTrialLog(log)) return c.getString(R.string.cf_system_trial);
                        java.util.List<String> outcomes = lines(results);
                        if (outcomes.contains("result=single-cpu-qualified")) return c.getString(R.string.cf_ui_trial);
                        if (outcomes.contains("result=default-pass")) return c.getString(R.string.cf_ui_default);
                        return c.getString(R.string.cf_ui_inconclusive);
                    }
                }
                if (line.equals("ikernel: pid 1 (/sbin/launchd) exits, status 0x5")
                        || line.equals("ikernel: pid 1 (/sbin/launchd) exits, status 0x85")) {
                    final String prefix = "ikernel: fatal guest breakpoint (/sbin/launchd pid 1): ";
                    for (int j = i - 1; j >= 0; j--) {
                        String detail = lines[j].trim();
                        if (detail.startsWith(prefix))
                            return c.getString(R.string.init_breakpoint, shorten(detail.substring(prefix.length())));
                    }
                }
                if (line.contains("launchd") || line.contains("pid 1 "))
                    return shorten(line);
                if (recent == null) recent = line;
            }
            // Nothing of launchd's: the last failure in the log, and said to be just that.
            return recent == null ? null : shorten("last log: " + recent);
        } catch (IOException e) {
            Log.w(TAG, "cannot read the end of " + log, e);
        }
        return null;
    }

    static String softwareReason(File log) {
        try {
            String[] lines = logTail(log).split("\n");
            String outcome = null;
            for (int i = lines.length - 1; i >= 0; --i) {
                String line = lines[i].trim();
                if (line.startsWith("panel920-vm: iOS startup ")) {
                    if (outcome == null) outcome = line;
                } else if (line.startsWith("ikernel: fatal:") && i + 1 < lines.length) {
                    return shorten(line + " " + lines[i + 1].trim());
                } else if (line.startsWith("ikernel: abort_with_payload (pid 1 /sbin/launchd)")
                        || line.startsWith("ikernel: fatal guest breakpoint (/sbin/launchd ")
                        || line.contains("Kernel panic") || line.startsWith("CANNOT LINK EXECUTABLE")
                        || line.startsWith("libpanelqemu.so:")
                        || line.startsWith("qemu-system-") || (line.startsWith("panel920-vm: ")
                        && !line.startsWith("panel920-vm: Linux guest started")
                        && !line.startsWith("panel920-vm: starting iOS "))) {
                    return shorten(line);
                }
            }
            return outcome;
        } catch (IOException e) {
            Log.w(TAG, "Cannot read software CPU serial output", e);
            return null;
        }
    }

    private static String shorten(String line) {
        return line.length() > 200 ? line.substring(0, 200) : line;
    }

    private static String logTail(File log) throws IOException {
        return logTail(log, 64 * 1024);
    }

    private static String logTail(File log, int limit) throws IOException {
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(log, "r")) {
            long end = f.length(), start = Math.max(0, end - limit);
            f.seek(start);
            byte[] bytes = new byte[(int) (end - start)];
            f.readFully(bytes);
            return new String(bytes, java.nio.charset.StandardCharsets.UTF_8);
        }
    }

    // Compare only after both UI services failed at the identified CoreFoundation location.
    // A successful workload comparison grants one trial boot. Only a guest that actually
    // reached its Home Screen with that CPU can carry the setting into the next boot.
    private static int qualifiedCpu(Context c, File home, String ikernel) {
        android.content.SharedPreferences prefs = c.getSharedPreferences("cf-workload-v3", Context.MODE_PRIVATE);
        String host = android.os.Build.FINGERPRINT;
        File log = new File(home, "ikernel.log");
        if (host.equals(prefs.getString("host", ""))) {
            int cpu = prefs.getInt("cpu", -1);
            if (cpu >= 0) {
                if (HomeReady.isSince(c, 0)) {
                    try (java.io.BufferedReader reader = new java.io.BufferedReader(new java.io.FileReader(log))) {
                        String marker = "ikernel: host CPU affinity set to " + cpu;
                        for (int i = 0; i < 16; i++) {
                            String line = reader.readLine();
                            if (line == null) break;
                            if (line.equals(marker) && MateX6Boot.singleGuest(reader.readLine())) return cpu;
                        }
                    } catch (IOException e) {
                        Log.w(TAG, "cannot confirm CPU used by the previous boot", e);
                    }
                }
                prefs.edit().remove("cpu").apply();
                return -1;
            }
            // In .3 this exact preflight error consumed the attempt before any guest test
            // started. A later ordinary boot may already have replaced the original crash log.
            if (host.equals(prefs.getString("storageFixHost", "")) || HomeReady.isSince(c, 0)) return -1;
            File summary = new File(home, "cf-workload.log");
            if (summary.length() > 256 || !lines(summary).equals(java.util.Arrays.asList(
                    "Result: comparison unavailable (AccessDeniedException).", "result=inconclusive"))) return -1;
        } else {
            if (!log.isFile() || HomeReady.isSince(c, 0)) return -1;
            if (!failedDesktopBoot(log)) return -1;
        }
        // Record the attempt before starting the fixture so an interrupted comparison is
        // not an automatic test loop every time the app is opened.
        prefs.edit().putString("host", host).putString("storageFixHost", host).remove("cpu").apply();
        int cpu = CfWorkload.compare(c, home, ikernel);
        if (cpu >= 0) prefs.edit().putInt("cpu", cpu).apply();
        return cpu;
    }

    private static boolean uiServicesFailed(String tail) {
        return uiCacheFailure(tail, "/System/Library/CoreServices/SpringBoard.app/SpringBoard")
                && uiCacheFailure(tail, "/usr/libexec/backboardd");
    }

    static boolean failedDesktopBoot(File log) {
        if (!log.isFile()) return false;
        try {
            String tail = logTail(log, 1024 * 1024);
            return tail.contains("ikernel: pid 1 (/sbin/launchd) exits, status 0x6") && uiServicesFailed(tail);
        } catch (IOException e) {
            Log.w(TAG, "cannot check previous UI service failures", e);
            return false;
        }
    }

    private static boolean uiCacheFailure(String tail, String image) {
        java.util.regex.Pattern crash = java.util.regex.Pattern.compile(
                "(?m)^ikernel: fatal guest breakpoint \\(" + java.util.regex.Pattern.quote(image)
                + " pid [0-9]+\\): CoreFoundation\\+0xc9ac, BRK #0xc470$");
        return crash.matcher(tail).find();
    }

    private static boolean setsEnv(java.util.List<String> args, String flag, String name) {
        for (int i = 0; i + 1 < args.size(); i++)
            if (args.get(i).equals(flag) && args.get(i + 1).startsWith(name)) return true;
        return false;
    }

    // Only this firmware build has been symbolicated. Preserve its choice across successful
    // starts, since each boot replaces ikernel.log. A different guest build uses its default.
    private static boolean useDynamicMethodCache(Context c, File home) {
        if (!Device.PHONE.build.equals("24B156")) return false;
        android.content.SharedPreferences prefs = c.getSharedPreferences("boot-compat", Context.MODE_PRIVATE);
        if (prefs.getBoolean("dynamic-method-cache-24B156", false)) return true;
        File log = new File(home, "ikernel.log");
        if (!log.isFile()) return false;
        try {
            String tail = logTail(log);
            if (!tail.contains("guest breakpoint (brk) (/sbin/launchd pid 1): signal 5 code 1 pc 0x18041f014 lr 0x18041e4cc ")
                    || !tail.contains("breakpoint image: /usr/lib/libobjc.A.dylib (image base 0x180404000)")
                    || !tail.contains("ikernel: pid 1 (/sbin/launchd) exits, status 0x5\n")) return false;
            prefs.edit().putBoolean("dynamic-method-cache-24B156", true).apply();
            return true;
        } catch (IOException e) {
            Log.w(TAG, "cannot check the previous launchd failure", e);
            return false;
        }
    }

    /**
     * For debugging, two files beside the root, absent normally, one argument per line:
     * ikernel.args, options for ikernel (tracing and the like), and ikernel.run, a guest
     * program and its arguments to run instead of launchd (a test, in the app's sandbox).
     * (A third, gpu-host.args, is the GPU's host's: Gpu.)
     */
    static java.util.List<String> lines(File f) {
        java.util.List<String> args = new java.util.ArrayList<>();
        if (!f.exists()) return args;
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null; )
                if (!line.trim().isEmpty()) args.add(line.trim());
        } catch (IOException e) {
            Log.w(TAG, "cannot read " + f, e);
        }
        return args;
    }

    /**
     * Makes the app another device: the one that runs is powered off and the choice is kept,
     * both under boot's lock, so a boot asked for meanwhile (an activity that came back while
     * the switch ran) waits and then starts the new device, never the old one again, and
     * never takes the old one's last moments for the new one running.
     */
    static synchronized boolean switchTo(Context c, Device d) {
        synchronized (bootLock) { ++generation; }
        try { stopSoftVm(c); }
        catch (IOException e) { Log.e(TAG, "Cannot stop software CPU for device switch", e); return false; }
        if (process == null) panelPort = savedPort(c);
        killAll();
        process = null;
        // The processes are ending, not ended: until the old system's panel link is gone a
        // boot would take it for a running system of the new device and start nothing.
        long deadline = android.os.SystemClock.uptimeMillis() + PANEL_GONE_MS;
        while (panelAnswers() && android.os.SystemClock.uptimeMillis() < deadline)
            android.os.SystemClock.sleep(50);
        Device.select(c, d);
        return Device.current(c) == d;
    }

    /** Powers the phone off: ends every guest process. */
    static synchronized void shutdown() {
        synchronized (bootLock) { ++generation; }
        try { if (application != null) stopSoftVm(application); }
        catch (IOException e) { Log.e(TAG, "Cannot stop software CPU", e); return; }
        killAll();
        process = null;
    }

    /**
     * Does a system serve the panel link? A connection alone does not say so: another
     * program may listen on the port (a Frida server's default is 27042, #114), and taken
     * for a running system it left the screen black with nothing booted. A panel sends its
     * power state, 'IDPW', to a client at once (kernel/hostlink.cpp, serve_client).
     */
    private static boolean panelAnswers() {
        int port = panelPort;
        if (port <= 0) return false;
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress("127.0.0.1", port), 300);
            s.setSoTimeout(1000);
            byte[] magic = new byte[4];
            new java.io.DataInputStream(s.getInputStream()).readFully(magic);
            return java.nio.ByteBuffer.wrap(magic).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt()
                    == PanelLink.POWER;
        } catch (IOException e) {
            return false;
        }
    }

    /**
     * Effective `--panel-port` from ikernel.args (last value wins, matching kernel/main.cpp),
     * or null when absent. Preserves 0 (disabled).
     */
    private static Integer overridePort(java.util.List<String> args) {
        Integer port = null;
        for (int i = 0; i < args.size(); i++) {
            String arg = args.get(i);
            if (!arg.startsWith("-")) break;
            if ("--panel-port".equals(arg) && i + 1 < args.size()) {
                try {
                    int p = Integer.parseInt(args.get(++i));
                    port = p > 0 && p < 65535 ? p : 0;
                } catch (NumberFormatException e) {
                    port = 0;
                }
            } else if (i + 1 < args.size()) {
                i++;  // every ikernel option takes one value
            }
        }
        return port;
    }

    /**
     * The port for a boot's panel link: PanelLink.PORT where it and the one after it (the
     * speaker's) can be bound, else the first such pair after them. The system killAll just
     * ended may hold its sockets a moment longer, so the usual pair is given a second.
     */
    private static int freePorts() {
        long deadline = android.os.SystemClock.uptimeMillis() + 1000;
        while (!canBind(PanelLink.PORT) || !canBind(PanelLink.PORT + 1)) {
            if (android.os.SystemClock.uptimeMillis() < deadline) {
                android.os.SystemClock.sleep(50);
                continue;
            }
            for (int port = PanelLink.PORT + 2; port < PanelLink.PORT + 34; port += 2) {
                if (canBind(port) && canBind(port + 1)) {
                    Log.w(TAG, "another program has port " + PanelLink.PORT + ": the panel link on " + port);
                    return port;
                }
            }
            break;  // none: as before, and ikernel.log says that it cannot listen
        }
        return PanelLink.PORT;
    }

    private static boolean canBind(int port) {
        try (java.net.ServerSocket s = new java.net.ServerSocket()) {
            s.setReuseAddress(true);  // as ikernel binds it (SO_REUSEADDR)
            s.bind(new InetSocketAddress("127.0.0.1", port));
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** The port the device's running system was booted with: kept for a later app process. */
    private static File portFile(Context c) {
        return new File(home(c), "panel.port");
    }

    private static int savedPort(Context c) {
        java.util.List<String> saved = lines(portFile(c));
        try {
            int port = saved.isEmpty() ? PanelLink.PORT : Integer.parseInt(saved.get(0));
            return port >= 0 && port < 65535 ? port : PanelLink.PORT;
        } catch (NumberFormatException e) {
            return PanelLink.PORT;
        }
    }

    private static void savePort(Context c, int port) {
        File f = portFile(c);
        if (port == PanelLink.PORT) {
            f.delete();
            return;
        }
        try (java.io.FileWriter w = new java.io.FileWriter(f)) {
            w.write(port + "\n");
        } catch (IOException e) {
            Log.w(TAG, "cannot keep the panel link's port", e);
        }
    }

    /**
     * Every guest process is an ikernel process of this app (others are not visible in
     * /proc); the GPU's host and its helpers go with them.
     */
    /**
     * Ends what a boot left: iOS's processes at once, then the GPU's host with SIGTERM, which it
     * takes as a quiesce, writing its pipeline cache, so the next boot does not compile again what
     * this one did (seconds of stalls on a driver whose creates are slow). A host that has not
     * ended in HOST_EXIT_MS is killed. Not on the main thread: boot's callers run it on their own.
     */
    private static void killAll() {
        long began = android.os.SystemClock.uptimeMillis();
        File[] entries = new File("/proc").listFiles();
        if (entries == null) return;
        int self = android.os.Process.myPid();
        int uid = android.os.Process.myUid();
        int mine = 0;
        java.util.List<Integer> hosts = new java.util.ArrayList<>();
        for (File e : entries) {
            int pid;
            try {
                pid = Integer.parseInt(e.getName());
            } catch (NumberFormatException x) {
                continue;
            }
            if (pid == self) continue;
            // A phone's /proc holds a thousand entries and most are other apps' processes: their
            // exe cannot be read (EACCES), so a readlink at each is a refused permission check,
            // and on a phone that is most of what this scan costs (AGENTS.md: seconds). The
            // owner of the directory is the process's uid: one stat, which never looks at the
            // exe, tells whose it is, and only this app's - ikernel's, the GPU host's - go on.
            try {
                if (Os.stat(e.getPath()).st_uid != uid) continue;
            } catch (ErrnoException x) {
                continue;
            }
            ++mine;
            try {
                String exe = Os.readlink("/proc/" + pid + "/exe");
                if (exe.endsWith("/libikernel.so")) {
                    android.os.Process.killProcess(pid);
                } else if (exe.endsWith("/" + Gpu.HOST)) {
                    hosts.add(pid);
                } else {
                    for (String program : Gpu.PROGRAMS)
                        if (exe.endsWith("/" + program)) android.os.Process.killProcess(pid);
                }
            } catch (ErrnoException x) {
                // not ours, or gone
            }
        }
        // What the scan cost, for a bug report: a phone's /proc is a thousand entries and this
        // used to readlink at nearly every one (AGENTS.md: seconds), so the number says whether
        // the uid check is doing what it is there for. Before the wait below, which is the GPU
        // host's time, not the scan's.
        Log.i(TAG, "killAll: " + entries.length + " entries, " + mine + " ours, "
                + (android.os.SystemClock.uptimeMillis() - began) + " ms");
        for (int pid : hosts) {
            try {
                Os.kill(pid, android.system.OsConstants.SIGTERM);
            } catch (ErrnoException x) {
                // gone
            }
        }
        long deadline = android.os.SystemClock.uptimeMillis() + HOST_EXIT_MS;
        for (int pid : hosts) {
            while (new File("/proc/" + pid).exists() && android.os.SystemClock.uptimeMillis() < deadline) {
                try {
                    Thread.sleep(50);
                } catch (InterruptedException x) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            if (new File("/proc/" + pid).exists()) android.os.Process.killProcess(pid);
        }
    }

    /**
     * How long the GPU's host may take to write its caches and end (killAll): past its own quiesce
     * deadline (2.5 s, gpu-host.cpp's exit_on_sigterm), so that a quiesce that takes its whole
     * time still reaches the last write.
     */
    private static final long HOST_EXIT_MS = 3000;
}
