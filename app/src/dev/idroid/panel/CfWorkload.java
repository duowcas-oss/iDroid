// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.util.Log;

import java.io.BufferedWriter;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.TimeUnit;

/** Compare ordinary guest CF object operations on this particular phone and installed firmware. */
final class CfWorkload {
    private static final String GUEST = "/usr/local/libexec/panel920/cfobjects";
    private static final String AFFINITY = "ikernel: host CPU affinity set to ";
    private static final String TARGET = "ikernel: fatal guest breakpoint (" + GUEST
            + " pid 100): CoreFoundation+0xc9ac, BRK #0xc470";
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
                StandardCharsets.UTF_8)) {
            try {
                Path root = home.getCanonicalFile().toPath().resolve("root");
                install(context, root);
                Path scratch = ownedDirectory(home.getCanonicalFile().toPath(), "cf-workload-scratch");
                long deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(TOTAL_MILLIS);
                Result baseline = run(ikernel, root, scratch, null, deadline, summary);
                if (baseline.passed) {
                    record(summary, "result=default-pass");
                    return -1;
                }
                if (baseline.targetFailure) {
                    Result first = run(ikernel, root, scratch, "first", deadline, summary);
                    if (first.passed && first.cpu >= 0) {
                        Result repeat = run(ikernel, root, scratch, Integer.toString(first.cpu), deadline, summary);
                        if (repeat.passed && repeat.cpu == first.cpu
                                && run(ikernel, root, scratch, null, deadline, summary).targetFailure) {
                            record(summary, "Result: default reproduced twice, CPU " + first.cpu
                                    + " passed twice. Try this CPU for the guest boot.");
                            record(summary, "result=single-cpu-qualified");
                            return first.cpu;
                        }
                    }
                }
                record(summary, "Result: no repeatable improvement established; keep ordinary scheduling.");
            } catch (IOException | SecurityException e) {
                record(summary, "Result: comparison unavailable (" + e.getClass().getSimpleName() + ").");
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                record(summary, "Result: comparison interrupted.");
            }
            if (pendingProcess()) {
                record(summary, "A worker is still exiting; defer boot.");
                record(summary, "result=inconclusive");
                return -2;
            }
            record(summary, "result=inconclusive");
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

    /** Require actual directories below the trusted app data, including every guest path component. */
    private static Path ownedDirectory(Path parent, String name) throws IOException {
        Path dir = parent.resolve(name);
        try {
            Files.createDirectory(dir);
        } catch (FileAlreadyExistsException e) {
            if (!Files.isDirectory(dir, LinkOption.NOFOLLOW_LINKS)) throw e;
        }
        return dir;
    }

    private static void install(Context context, Path root) throws IOException {
        if (!Files.isDirectory(root, LinkOption.NOFOLLOW_LINKS)) throw new IOException("Missing guest root");
        Path dir = root;
        for (String name : new String[]{"usr", "local", "libexec", "panel920"})
            dir = ownedDirectory(dir, name);

        Path destination = dir.resolve("cfobjects"), tmp = Files.createTempFile(dir, ".cfobjects-", ".tmp");
        try {
            try (InputStream in = context.getAssets().open("diagnostics/cfobjects")) {
                Files.copy(in, tmp, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            }
            if (!tmp.toFile().setExecutable(true, true)) throw new IOException("Cannot install executable");
            // Link only once the file is complete. Never replace an existing guest file.
            try {
                Files.createLink(destination, tmp);
            } catch (FileAlreadyExistsException e) {
                long size = Files.size(tmp);
                if (!Files.isRegularFile(destination, LinkOption.NOFOLLOW_LINKS) || size > 1024 * 1024
                        || Files.size(destination) != size
                        || !Arrays.equals(Files.readAllBytes(tmp), Files.readAllBytes(destination))) throw e;
            }
        } finally {
            Files.deleteIfExists(tmp);
        }
    }

    private static final class Result {
        boolean targetFailure;
        boolean passed;
        int cpu = -1;
        String stage = "none";

        void parse(byte[] bytes, int exit) {
            boolean matchingLocation = false;
            for (String line : new String(bytes, StandardCharsets.UTF_8).split("\n")) {
                if (line.equals(TARGET)) matchingLocation = true;
                if (line.startsWith(AFFINITY)) {
                    try {
                        cpu = Integer.parseInt(line.substring(AFFINITY.length()));
                    } catch (NumberFormatException e) {
                        cpu = -1;
                    }
                }
                switch (line) {
                    case "CFPROBE START":
                    case "CFPROBE STRINGS":
                    case "CFPROBE DICTIONARY":
                    case "CFPROBE THREAD":
                    case "CFPROBE PASS":
                        stage = line.substring(8);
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

    private static Result run(String ikernel, Path root, Path scratch, String cpu, long deadline,
                              BufferedWriter summary) throws IOException, InterruptedException {
        long timeout = Math.min(RUN_MILLIS, TimeUnit.NANOSECONDS.toMillis(deadline - System.nanoTime()));
        if (timeout <= 0) throw new IOException("Comparison deadline");
        List<String> command = new ArrayList<>();
        Collections.addAll(command, ikernel, "--root", root.toString(), "--scratch", scratch.toString(),
                "--panel-port", "0", "-e", "OBJC_DISABLE_PREOPTIMIZED_CACHES=YES");
        if (cpu != null) Collections.addAll(command, "--single-cpu", cpu);
        command.add(GUEST);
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
            result.parse(capture.output.toByteArray(), exit);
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
