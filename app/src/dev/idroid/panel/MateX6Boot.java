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
        String choice = "first";
        if (host.equals(prefs.getString("host", ""))) {
            String prior = prefs.getString("token", "");
            if (prior.isEmpty()) return null;
            int selected = ordinary && HomeReady.isSince(c, 0) ? previousCpu(log, prior) : -1;
            if (selected < 0) {
                // This host has spent its trial, even on interruption or a change of boot args.
                prefs.edit().remove("token").commit();
                return null;
            }
            choice = Integer.toString(selected);
        } else {
            if (!ordinary || HomeReady.isSince(c, 0)) return null;
            SharedPreferences diagnostic = c.getSharedPreferences("cf-workload-v3", Context.MODE_PRIVATE);
            if (!host.equals(diagnostic.getString("host", ""))
                    || !host.equals(diagnostic.getString("storageFixHost", ""))
                    || diagnostic.getInt("cpu", -1) >= 0) return null;
            File summary = new File(home, "cf-workload.log");
            if (summary.length() > 1024 || !Kernel.lines(summary).equals(Arrays.asList(
                    "Starting default", "default: exit=0, last stage=PASS, selected CPU=-1, matching CF failure=false",
                    "result=default-pass"))) return null;
            File archived = new File(home, "ikernel-previous-failed-boot.log");
            if (previousCpu(log, null) >= 0 || previousCpu(archived, null) >= 0
                    || !(Kernel.failedDesktopBoot(log) || Kernel.failedDesktopBoot(archived))) return null;
        }
        // Persist before starting. A killed app can only continue on this CPU if the guest
        // reached its Home Screen AND this exact launch reported its numeric affinity.
        String token = UUID.randomUUID() + " " + choice;
        if (!prefs.edit().putString("host", host).putString("token", token).commit()) return null;
        return new MateX6Boot(choice, token);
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

    private static int previousCpu(File log, String expectedToken) {
        if (!log.isFile()) return -1;
        try (BufferedReader r = new BufferedReader(new FileReader(log))) {
            if (expectedToken != null && !(PREFIX + expectedToken).equals(r.readLine())) return -1;
            for (int i = 0; i < 16; i++) {
                String line = r.readLine();
                if (line == null) break;
                if (line.startsWith(AFFINITY)) {
                    int number = Integer.parseInt(line.substring(AFFINITY.length()));
                    if (number >= 0 && (expectedToken == null || expectedToken.endsWith(" first")
                            || expectedToken.endsWith(" " + number))) return number;
                    return -1;
                }
            }
        } catch (IOException | NumberFormatException e) {
            Log.w("iDroid", "Cannot identify the CPU of the previous boot", e);
        }
        return -1;
    }
}
