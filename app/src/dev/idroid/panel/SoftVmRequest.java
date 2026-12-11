// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

/** A one-shot request placed by the device owner with run-as. No intent or socket accepts requests. */
final class SoftVmRequest {
    private static final String BASE = "softvm-test.";
    private final Path dir, claim;
    private final SharedPreferences receipts;
    private String token = "-";
    String rejected;

    private SoftVmRequest(Context c) {
        dir = c.getNoBackupFilesDir().toPath();
        claim = dir.resolve(BASE + "processing");
        receipts = c.getSharedPreferences("softvm-usb-receipts", Context.MODE_PRIVATE);
    }

    static boolean pending(Context c) {
        File dir = c.getNoBackupFilesDir();
        return new File(dir, BASE + "request").exists() || new File(dir, BASE + "processing").exists();
    }

    /** Called only under Kernel's boot lock. The claimed file survives process death. */
    static SoftVmRequest take(Context c) throws IOException {
        if (!pending(c)) return null;
        SoftVmRequest r = new SoftVmRequest(c);
        boolean interrupted = Files.exists(r.claim, LinkOption.NOFOLLOW_LINKS);
        if (!interrupted) Files.move(r.dir.resolve(BASE + "request"), r.claim, StandardCopyOption.ATOMIC_MOVE);
        if (!Files.isRegularFile(r.claim, LinkOption.NOFOLLOW_LINKS) || Files.size(r.claim) > 33) {
            r.rejected = "invalid";
            return r;
        }
        String input = new String(Files.readAllBytes(r.claim), StandardCharsets.US_ASCII);
        if (!input.matches("[0-9a-f]{32}\\n?")) {
            r.rejected = "invalid";
            return r;
        }
        r.token = input.substring(0, 32);
        String previous = r.receipts.getString(r.token, "");
        if (interrupted) {
            r.rejected = previous.isEmpty() || "processing".equals(previous) ? "interrupted" : previous;
        } else if (!previous.isEmpty()) {
            r.rejected = "consumed";
        } else {
            long age = System.currentTimeMillis() - Files.getLastModifiedTime(r.claim).toMillis();
            if (age > 300000L || age < -30000L) r.rejected = "stale";
        }
        if (r.rejected == null && !r.receipts.edit().putString(r.token, "processing").commit())
            throw new IOException("Cannot record software CPU test request");
        return r;
    }

    void finish(String status) throws IOException {
        if (!"-".equals(token) && !"consumed".equals(status)
                && !receipts.edit().putString(token, status).commit()) throw new IOException("Cannot record software CPU test outcome");
        Path tmp = Files.createTempFile(dir, BASE, ".tmp");
        try {
            try (FileOutputStream out = new FileOutputStream(tmp.toFile())) {
                out.write((token + " " + status + "\n").getBytes(StandardCharsets.US_ASCII));
                out.getFD().sync();
            }
            Files.move(tmp, dir.resolve(BASE + "result"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            Files.delete(claim);
        } finally {
            Files.deleteIfExists(tmp);
        }
    }
}
