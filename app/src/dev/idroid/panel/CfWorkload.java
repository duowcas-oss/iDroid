// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.util.Log;

import java.io.BufferedWriter;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.Channels;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NotDirectoryException;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.ArrayList;
import java.util.EnumSet;
import java.util.Collections;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.TimeUnit;

/** Compare ordinary guest CF object operations on this particular phone and installed firmware. */
final class CfWorkload {
    private static final String GUEST_TMP = "/private/var/tmp/";
    private static final String AFFINITY = "ikernel: host CPU affinity set to ";
    private static final int OUTPUT_LIMIT = 128 * 1024;
    private static final long RUN_MILLIS = 10_000;
    private static final long TOTAL_MILLIS = 32_000;
    private static volatile Process pending;

    private CfWorkload() {}

    static boolean pendingProcess() {
        Process p = pending;
        return p != null && p.isAlive();
    }

    /** -1 keeps ordinary scheduling; -2 requires the caller to defer boot until the worker exits. */
    static synchronized int compare(Context context, File home, String ikernel) {
        if (pendingProcess()) return -2;
        try (BufferedWriter summary = Files.newBufferedWriter(new File(home, "cf-workload.log").toPath(),
                StandardCharsets.UTF_8, StandardOpenOption.CREATE, StandardOpenOption.WRITE,
                StandardOpenOption.TRUNCATE_EXISTING, LinkOption.NOFOLLOW_LINKS)) {
            int selectedCpu = -1;
            String outcome = "result=inconclusive";
            String step = "resolve-home";
            Path fixture = null;
            try {
                Path privateHome = home.getCanonicalFile().toPath();
                Path root = privateHome.resolve("root");
                // fwprep prepares this Data directory for temporary files. The System tree can be read-only.
                Path dir = privateHome;
                for (String component : new String[]{"root", "private", "var", "tmp"}) {
                    step = "validate-" + component;
                    dir = dir.resolve(component);
                    if (!Files.readAttributes(dir, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS).isDirectory())
                        throw new NotDirectoryException(component);
                }
                step = "prepare-scratch";
                Path scratch = ownedDirectory(privateHome, "cf-workload-scratch");
                String name = "panel920-cfobjects-" + UUID.randomUUID() + ".macho";
                String guest = GUEST_TMP + name;
                Path candidate = dir.resolve(name);
                step = "open-apk-asset";
                try (InputStream in = context.getAssets().open("diagnostics/cfobjects")) {
                    // Open exclusively in a single operation. The loader reads the Mach-O as data.
                    step = "create-fixture";
                    try (OutputStream out = Channels.newOutputStream(Files.newByteChannel(candidate,
                            EnumSet.of(StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE),
                            PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------"))))) {
                        fixture = candidate;
                        step = "copy-fixture";
                        byte[] block = new byte[8192];
                        int n;
                        while ((n = in.read(block)) != -1) out.write(block, 0, n);
                    }
                }
                step = "run-workload";
                long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(TOTAL_MILLIS);
                Result baseline = run(ikernel, root, scratch, guest, null, deadline, summary);
                if (baseline.passed) {
                    outcome = "result=default-pass";
                } else if (baseline.targetFailure) {
                    Result first = run(ikernel, root, scratch, guest, "first", deadline, summary);
                    if (first.passed && first.cpu >= 0) {
                        Result repeat = run(ikernel, root, scratch, guest, Integer.toString(first.cpu), deadline, summary);
                        if (repeat.passed && repeat.cpu == first.cpu
                                && run(ikernel, root, scratch, guest, null, deadline, summary).targetFailure) {
                            record(summary, "Result: default reproduced twice, CPU " + first.cpu
                                    + " passed twice. Try this CPU for the guest boot.");
                            outcome = "result=single-cpu-qualified";
                            selectedCpu = first.cpu;
                        }
                    }
                }
                if ("result=inconclusive".equals(outcome))
                    record(summary, "Result: no repeatable improvement established; keep ordinary scheduling.");
            } catch (IOException | SecurityException | UnsupportedOperationException e) {
                record(summary, "Result: comparison unavailable; stage=" + step + ", error=" + e.getClass().getSimpleName());
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                record(summary, "Result: comparison interrupted; stage=" + step);
            } finally {
                if (fixture != null) {
                    try {
                        Files.deleteIfExists(fixture);
                    } catch (IOException | SecurityException e) {
                        record(summary, "stage=remove-fixture, error=" + e.getClass().getSimpleName());
                    }
                }
            }
            if (pendingProcess()) {
                record(summary, "A worker is still exiting; defer boot.");
                record(summary, "result=inconclusive");
                return -2;
            }
            record(summary, outcome);
            return selectedCpu;
        } catch (IOException | SecurityException e) {
            Log.w("iDroid", "Cannot save the CF workload summary", e);
        }
        return pendingProcess() ? -2 : -1;
    }

    private static void record(BufferedWriter out, String line) throws IOException {
        out.write(line);
        out.newLine();
        out.flush();
    }

    /** Create or reuse the process working directory, only directly under trusted app data. */
    private static Path ownedDirectory(Path parent, String name) throws IOException {
        Path dir = parent.resolve(name);
        try {
            Files.createDirectory(dir);
        } catch (FileAlreadyExistsException e) {
            if (!Files.isDirectory(dir, LinkOption.NOFOLLOW_LINKS)) throw e;
        }
        return dir;
    }

    private static final class Result {
        boolean targetFailure;
        boolean passed;
        int cpu = -1;
        String stage = "none";

        void parse(byte[] bytes, int exit, String guest) {
            String target = "ikernel: fatal guest breakpoint (" + guest
                    + " pid 100): CoreFoundation+0xc9ac, BRK #0xc470";
            boolean matchingLocation = false;
            String[] lines = new String(bytes, StandardCharsets.UTF_8).split("\n");
            for (int i = 0; i < lines.length; i++) {
                String line = lines[i];
                if (line.equals(target)) matchingLocation = true;
                if (line.startsWith(AFFINITY)) {
                    try {
                        cpu = i + 1 < lines.length && MateX6Boot.singleGuest(lines[i + 1])
                                ? Integer.parseInt(line.substring(AFFINITY.length())) : -1;
                    } catch (NumberFormatException e) {
                        cpu = -1;
                    }
                }
                switch (line) {
                    case "CFPROBE START":
                    case "CFPROBE STRINGS":
                    case "CFPROBE DICTIONARY":
                    case "CFPROBE THREAD":
                    case "CFPROBE BUNDLES":
                    case "CFPROBE PASS":
                        stage = line.substring(8);
                        break;
                    case "CFBUNDLE CREATE CoreFoundation":
                    case "CFBUNDLE READ CoreFoundation":
                    case "CFBUNDLE CREATE Foundation":
                    case "CFBUNDLE CREATE SpringBoard":
                    case "CFBUNDLE READ Foundation":
                    case "CFBUNDLE READ SpringBoard":
                        stage = line;
                        break;
                    default:
                        break;
                }
            }
            targetFailure = exit != 0 && matchingLocation;
            passed = exit == 0 && !matchingLocation && stage.equals("PASS");
        }
    }

    /** Drain even excessive output so the subprocess never blocks on its pipe. Reject a truncated transcript. */
    private static final class Capture extends Thread {
        private final InputStream in;
        private final ByteArrayOutputStream output = new ByteArrayOutputStream();
        private boolean complete, overflow;

        Capture(InputStream in) {
            super("CF workload output");
            this.in = in;
            setDaemon(true);
        }

        @Override public void run() {
            byte[] block = new byte[4096];
            try (InputStream stream = in) {
                int n;
                while ((n = stream.read(block)) != -1) {
                    if (n > OUTPUT_LIMIT - output.size()) overflow = true;
                    if (!overflow) output.write(block, 0, n);
                }
                complete = !overflow;
            } catch (IOException e) {
                complete = false;
            }
        }
    }

    private static Result run(String ikernel, Path root, Path scratch, String guest, String cpu, long deadline,
                              BufferedWriter summary) throws IOException, InterruptedException {
        long timeout = Math.min(RUN_MILLIS, TimeUnit.NANOSECONDS.toMillis(deadline - System.nanoTime()));
        if (timeout <= 0) throw new IOException("Comparison deadline");
        List<String> command = new ArrayList<>();
        Collections.addAll(command, ikernel, "--root", root.toString(), "--scratch", scratch.toString(),
                "--panel-port", "0", "-e", "OBJC_DISABLE_PREOPTIMIZED_CACHES=YES");
        if (cpu != null) Collections.addAll(command, "--single-cpu", cpu);
        command.add(guest);
        String mode = cpu == null ? "default" : "single-cpu " + cpu;
        record(summary, "Starting " + mode);
        Process p = new ProcessBuilder(command).directory(scratch.toFile()).redirectErrorStream(true).start();
        pending = p;
        try {
            p.getOutputStream().close();
            Capture capture = new Capture(p.getInputStream());
            capture.start();
            Result result = new Result();
            if (!p.waitFor(timeout, TimeUnit.MILLISECONDS)) {
                record(summary, mode + ": timed out.");
                return result;
            }
            capture.join(750);
            int exit = p.exitValue();
            if (capture.isAlive() || !capture.complete) {
                record(summary, mode + ": incomplete output; exit=" + exit);
                return result;
            }
            result.parse(capture.output.toByteArray(), exit, guest);
            record(summary, mode + ": exit=" + exit + ", last stage=" + result.stage
                    + ", selected CPU=" + result.cpu + ", matching CF failure=" + result.targetFailure);
            return result;
        } finally {
            if (p.isAlive()) {
                p.destroyForcibly();
                p.waitFor(2, TimeUnit.SECONDS);
            }
            if (!p.isAlive()) pending = null;
        }
    }
}
