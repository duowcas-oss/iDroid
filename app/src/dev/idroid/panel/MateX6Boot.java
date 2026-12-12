// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.UUID;

/** One whole-system scheduling trial when the short Foundation workload passed on a Mate X6. */
final class MateX6Boot {
    private static final String PREFIX = "panel920: Mate X6 whole-system CPU trial ";
    private static final String AFFINITY = "ikernel: host CPU affinity set to ";
    private static final String CPUS = "ikernel: guest CPUs ";
    private static final String SINGLE = CPUS + "logical=1 physical=1";
    // Version 0 pinned the host thread but still exposed every configured CPU to iOS.
    private static final int TOPOLOGY_VERSION = 1;
    final String cpu;
    private final String token;

    private MateX6Boot(String cpu, String token) {
        this.cpu = cpu;
        this.token = token;
    }

    /** Called under Kernel.boot's lock, before losing the previous log or home-ready marker. */
    static MateX6Boot plan(Context c, File home, boolean ordinary) {
        if (!"HUAWEI".equalsIgnoreCase(Build.MANUFACTURER) || !"ICL-AL20".equals(Build.MODEL)
                || Device.current(c) != Device.PHONE || !"24B156".equals(Device.PHONE.build)) return null;
        SharedPreferences prefs = c.getSharedPreferences("mate-x6-system-boot", Context.MODE_PRIVATE);
        File log = new File(home, "ikernel.log");
        String host = Build.FINGERPRINT;
        boolean known = host.equals(prefs.getString("host", ""));
        int version = known ? prefs.getInt("topologyVersion", 0) : 0;
        String prior = known ? prefs.getString("token", "") : "";
        if (version != 0 && (version != TOPOLOGY_VERSION || prior.isEmpty())) return null;

        boolean ready = HomeReady.isSince(c, 0);
        String choice = null;
        if (ordinary && ready && !prior.isEmpty()) {
            // Keep a successful legacy selection. The very next boot must also confirm the guest count.
            Header last = header(log);
            if (prior.equals(last.token) && last.verified(version)) choice = Integer.toString(last.cpu);
        } else if (ordinary && !ready && version == 0 && defaultPassed(c, home, host)
                && failedBoot(log, new File(home, "ikernel-previous-failed-boot.log"), known, prior)) {
            choice = "first";
        }
        if (choice == null) {
            // In particular, do not turn an interrupted upgrade into another attempt on next launch.
            if (known) prefs.edit().putInt("topologyVersion", TOPOLOGY_VERSION).remove("token").commit();
            return null;
        }
        // Persist the one-shot decision before starting, including across an app process restart.
        String token = UUID.randomUUID() + " " + choice;
        if (!prefs.edit().putString("host", host).putInt("topologyVersion", TOPOLOGY_VERSION)
                .putString("token", token).commit()) return null;
        return new MateX6Boot(choice, token);
    }

    private static boolean defaultPassed(Context c, File home, String host) {
        SharedPreferences diagnostic = c.getSharedPreferences("cf-workload-v3", Context.MODE_PRIVATE);
        if (!host.equals(diagnostic.getString("host", ""))
                || !host.equals(diagnostic.getString("storageFixHost", ""))
                || diagnostic.getInt("cpu", -1) >= 0) return false;
        File summary = new File(home, "cf-workload.log");
        return summary.length() <= 1024 && Kernel.lines(summary).equals(Arrays.asList(
                "Starting default", "default: exit=0, last stage=PASS, selected CPU=-1, matching CF failure=false",
                "result=default-pass"));
    }

    private static boolean failedBoot(File log, File archived, boolean known, String prior) {
        Header last = header(log);
        // An outstanding legacy trial must itself have failed at the known location. An older
        // archived crash cannot establish that a subsequently interrupted attempt finished.
        if (!prior.isEmpty()) return prior.equals(last.token) && last.verified(0) && Kernel.failedDesktopBoot(log);
        Header saved = header(archived);
        // The older app removed its token when it fell back to normal scheduling. Accept a
        // completed affinity-only trial for this host, never a custom --single-cpu log.
        if (last.attempted()) return known && last.verified(0) && Kernel.failedDesktopBoot(log);
        if (saved.attempted()) return known && saved.verified(0) && Kernel.failedDesktopBoot(archived);
        // A plain archived crash can predate a spent legacy attempt. Require a new failure in that case.
        return Kernel.failedDesktopBoot(log) || (!known && Kernel.failedDesktopBoot(archived));
    }

    void startLog(File log) throws IOException {
        try (FileOutputStream out = new FileOutputStream(log)) {
            out.write((PREFIX + token + "\n").getBytes(StandardCharsets.US_ASCII));
        }
    }

    static boolean isTrialLog(File log) throws IOException {
        try (BufferedReader r = new BufferedReader(new FileReader(log))) {
            String line = r.readLine();
            return line != null && line.startsWith(PREFIX);
        }
    }

    static boolean usedSoftwarePacga(File log) throws IOException {
        try (BufferedReader r = new BufferedReader(new FileReader(log))) {
            for (int i = 0; i < 32; ++i) {
                String line = r.readLine();
                if (line == null) break;
                if (line.equals("ikernel: PACGA backend=software")) return true;
            }
        }
        return false;
    }

    // The workload and a later full boot must agree on the two consecutive kernel records.
    static boolean singleGuest(String line) {
        return line != null && (line.equals(SINGLE) || line.startsWith(SINGLE + " "));
    }

    private static final class Header {
        String token;
        int cpu = -1;
        boolean affinity, topology, single;

        boolean attempted() { return token != null || affinity; }

        boolean verified(int version) {
            return token != null && cpu >= 0
                    && token.matches("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12} (first|" + cpu + ")")
                    && (version == 0 ? !topology : single);
        }
    }

    private static Header header(File log) {
        Header h = new Header();
        if (!log.isFile()) return h;
        try (BufferedReader r = new BufferedReader(new FileReader(log))) {
            for (int i = 0; i <= 16; i++) {
                String line = r.readLine();
                if (line == null) break;
                if (i == 0 && line.startsWith(PREFIX)) h.token = line.substring(PREFIX.length());
                if (line.startsWith(AFFINITY)) {
                    h.affinity = true;
                    String number = line.substring(AFFINITY.length());
                    int cpu = Integer.parseInt(number);
                    String next = r.readLine();
                    h.topology = next != null && next.startsWith(CPUS);
                    h.single = singleGuest(next);
                    if (number.equals(Integer.toString(cpu))) h.cpu = cpu;
                    break;
                }
            }
        } catch (IOException | NumberFormatException e) {
            Log.w("iDroid", "Cannot identify the CPU of the previous boot", e);
        }
        return h;
    }
}
