// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;

// Run tests/host/matex6-boot.sh. Only the Android APIs and the planner's collaborators are stubbed.
enum Device {
    PHONE, WATCH;
    String build = "24B156";
    static Device selected = PHONE;
    static Device current(Context c) { return selected; }
}

class HomeReady {
    static boolean ready;
    static boolean isSince(Context c, long ms) { return ready; }
}

class Kernel {
    static List<String> lines(File f) {
        try { return Files.readAllLines(f.toPath()); }
        catch (IOException e) { return new ArrayList<>(); }
    }

    // The Kernel crash classifier itself is outside this test.
    static boolean failedDesktopBoot(File f) { return lines(f).contains("matched desktop failure"); }
}

public class MateX6BootTest {
    private static final String FAILED = "matched desktop failure\n";
    private static final String PIN = "ikernel: host CPU affinity set to ";
    private static final String ONE = "ikernel: guest CPUs logical=1 physical=1";
    private static final String PASS = "Starting default\n"
            + "default: exit=0, last stage=PASS, selected CPU=-1, matching CF failure=false\n"
            + "result=default-pass\n";
    private static final String OLD = UUID.randomUUID() + " first";
    private static final String LEGACY = "panel920: Mate X6 whole-system CPU trial " + OLD + "\n" + PIN + "5\n";
    private static File work;
    private static int checks;
    private final File home, log, saved, summary;
    private final Context context = new Context();
    private final SharedPreferences prefs = context.getSharedPreferences("mate-x6-system-boot", 0);
    private final SharedPreferences cf = context.getSharedPreferences("cf-workload-v3", 0);

    private static void write(File f, String text) throws IOException {
        Files.write(f.toPath(), text.getBytes(StandardCharsets.US_ASCII));
    }

    private MateX6BootTest() throws IOException {
        home = Files.createTempDirectory(work.toPath(), "host").toFile();
        log = new File(home, "ikernel.log");
        saved = new File(home, "ikernel-previous-failed-boot.log");
        summary = new File(home, "cf-workload.log");
        cf.edit().putString("host", Build.FINGERPRINT).putString("storageFixHost", Build.FINGERPRINT).commit();
        HomeReady.ready = false;
        write(summary, PASS);
        write(log, FAILED);
    }

    private static MateX6BootTest legacy(boolean outstanding) throws IOException {
        MateX6BootTest t = new MateX6BootTest();
        t.prefs.edit().putString("host", Build.FINGERPRINT).putString("token", outstanding ? OLD : "").commit();
        write(t.log, LEGACY + FAILED);
        return t;
    }

    private void plan(String expected, String what) throws IOException {
        MateX6Boot trial = MateX6Boot.plan(context, home, true);
        String actual = trial == null ? null : trial.cpu;
        if (!java.util.Objects.equals(actual, expected))
            throw new AssertionError(what + ": expected " + expected + ", got " + actual);
        if (trial != null) {
            trial.startLog(log);
            if (!MateX6Boot.isTrialLog(log)) throw new AssertionError("missing trial header");
        }
        checks++;
    }

    private void finish(boolean ready, String body) throws IOException {
        Files.write(log.toPath(), body.getBytes(StandardCharsets.US_ASCII), java.nio.file.StandardOpenOption.APPEND);
        HomeReady.ready = ready;
    }

    public static void main(String[] args) throws IOException {
        work = new File(args[0]);
        MateX6BootTest t = new MateX6BootTest();
        t.plan("first", "arm optional scheduling trial");
        t.finish(true, "ikernel: PACGA probe status=mismatch format=ok repeat=ok cross_thread=mismatch\n"
                + "ikernel: keeping normal affinity after PACGA mismatch\n"
                + "ikernel: guest CPUs logical=8 physical=6 source=affinity\n"
                + "ikernel: PACGA backend=software\n");
        if (!MateX6Boot.usedSoftwarePacga(t.log)) throw new AssertionError("software result missing");
        t.plan(null, "software boot never confirms a pinned CPU");
        write(t.log, "ikernel: PACGA backend=native\n");
        if (MateX6Boot.usedSoftwarePacga(t.log)) throw new AssertionError("native mistaken for software");
        t = new MateX6BootTest();
        t.plan("first", "first eligible trial");
        t.finish(true, PIN + "7\n" + ONE + " cacheline=64\n");
        t.plan("7", "reuse verified CPU with additional topology fields");
        t.finish(true, PIN + "7\n" + ONE + "\n");
        t.plan("7", "reuse verified CPU with exact topology");
        t.finish(true, PIN + "3\n" + ONE + "\n");
        t.plan(null, "CPU differs from requested number");

        t = legacy(true);
        HomeReady.ready = true;
        write(t.log, LEGACY);
        t.plan("5", "prior release reached Home with CPU 5");
        t.finish(true, PIN + "5\n");
        t.plan(null, "new boot requires topology too");

        t = legacy(true);
        t.plan("first", "prior release failed despite confirmed pin");
        t.finish(false, PIN + "5\n" + ONE + "\n" + FAILED);
        t.plan(null, "new topology failed");
        write(t.saved, LEGACY + FAILED);
        t.plan(null, "old failure cannot grant another attempt");
        t = legacy(false);
        write(t.saved, LEGACY + FAILED);
        write(t.log, FAILED);
        t.plan("first", "prior release already returned to default scheduling");
        t = legacy(false);
        write(t.log, FAILED);
        t.plan("first", "completed new failure under default scheduling");
        t = legacy(false);
        write(t.saved, FAILED);
        write(t.log, "");
        t.plan(null, "stale ordinary archive after a spent legacy trial");
        t = legacy(false);
        write(t.log, LEGACY.replace(OLD, "bogus first") + FAILED);
        t.plan(null, "malformed archived trial identifier");
        t = new MateX6BootTest();
        write(t.saved, FAILED);
        write(t.log, "");
        t.plan("first", "fresh host has a matching archived failure");
        t.finish(true, PIN + "0\n" + ONE + "\n");
        t.plan("0", "host CPU zero is valid");

        for (String interrupted : new String[]{LEGACY, FAILED, LEGACY.replace(OLD, "wrong first") + FAILED,
                LEGACY + ONE + "\n" + FAILED}) {
            t = legacy(true);
            write(t.log, interrupted);
            write(t.saved, LEGACY + FAILED);
            t.plan(null, "stale archive is insufficient during upgrade");
            write(t.log, LEGACY + FAILED);
            t.plan(null, "another launch cannot renew interrupted state");
        }
        for (String invalid : new String[]{"", PIN + "1\n", PIN + "1\n" + ONE + "0\n",
                PIN + "0\nother line\n" + ONE + "\n", PIN + "x\n" + ONE + "\n", PIN + "-1\n" + ONE + "\n"}) {
            t = new MateX6BootTest();
            t.plan("first", "start validation example");
            t.finish(true, invalid);
            t.plan(null, "reject incomplete or invalid evidence: " + invalid);
        }
        t = new MateX6BootTest();
        t.plan("first", "start interruption example");
        t.plan(null, "interrupted");
        write(t.log, FAILED);
        t.plan(null, "interrupted launch cannot repeat");
        t = new MateX6BootTest();
        t.plan("first", "start stale token example");
        write(t.log, LEGACY + ONE + "\n");
        HomeReady.ready = true;
        t.plan(null, "Home marker with a different launch token");
        t = new MateX6BootTest();
        t.plan("first", "start changed arguments example");
        t.finish(true, PIN + "5\n" + ONE + "\n");
        if (MateX6Boot.plan(t.context, t.home, false) != null) throw new AssertionError("argument change");
        t.plan(null, "normal boot cannot resume after arguments changed");

        t = new MateX6BootTest();
        Build.MODEL = "other";
        t.plan(null, "different model");
        Build.MODEL = "ICL-AL20";
        Device.selected = Device.WATCH;
        t.plan(null, "watch");
        Device.selected = Device.PHONE;
        Device.PHONE.build = "other";
        t.plan(null, "different firmware");
        Device.PHONE.build = "24B156";
        if (MateX6Boot.plan(t.context, t.home, false) != null) throw new AssertionError("custom boot");
        HomeReady.ready = true;
        t.plan(null, "ordinary boot reached Home");
        HomeReady.ready = false;
        write(t.log, PIN + "3\n" + FAILED);
        t.plan(null, "custom affinity");
        write(t.log, FAILED);
        write(t.summary, PASS + "extra\n");
        t.plan(null, "unrecognized summary");
        write(t.summary, PASS);
        t.cf.edit().putInt("cpu", 2).commit();
        t.plan(null, "already workload-qualified");
        t.cf.edit().remove("cpu").putString("host", "other-host").commit();
        t.plan(null, "unrelated workload host");
        t.cf.edit().putString("host", Build.FINGERPRINT).commit();
        t.prefs.writable = false;
        t.plan(null, "failed persistence");
        t.prefs.writable = true;
        t.plan("first", "successful persistence");
        System.out.println("Mate X6 boot planner checks passed: " + checks);
    }
}
