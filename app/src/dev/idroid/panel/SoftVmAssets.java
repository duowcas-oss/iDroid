// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

/** Verified, content-addressed kernel and initrd. Both are data read by the installed emulator. */
final class SoftVmAssets {
    static final String PREFIX = "softvm/";
    final File linux, initrd;

    private SoftVmAssets(File linux, File initrd) {
        this.linux = linux;
        this.initrd = initrd;
    }

    static SoftVmAssets prepare(Context c, File dir) throws IOException {
        try (BufferedReader manifest = new BufferedReader(new InputStreamReader(
                c.getAssets().open(PREFIX + "SHA256SUMS"), StandardCharsets.US_ASCII))) {
            String kernel = hash(manifest.readLine(), "linux");
            String ramdisk = hash(manifest.readLine(), "initrd.gz");
            if (manifest.readLine() != null) throw new IOException("Unexpected software CPU manifest entry");
            return new SoftVmAssets(install(c, dir, "linux", kernel), install(c, dir, "initrd.gz", ramdisk));
        }
    }

    private static String hash(String line, String name) throws IOException {
        if (line == null || line.length() != 66 + name.length() || !line.endsWith("  " + name)
                || !line.substring(0, 64).matches("[0-9a-f]{64}"))
            throw new IOException("Invalid digest for " + name);
        return line.substring(0, 64);
    }

    private static File install(Context c, File dir, String name, String want) throws IOException {
        File dest = new File(dir, name + "-" + want);
        if (dest.isFile()) {
            try (InputStream in = new FileInputStream(dest)) {
                if (want.equals(copyDigest(in, null))) return dest;
            }
        }
        File staging = File.createTempFile("image-", ".part", dir);
        try {
            try (InputStream in = c.getAssets().open(PREFIX + name);
                 FileOutputStream out = new FileOutputStream(staging)) {
                if (!want.equals(copyDigest(in, out))) throw new IOException("Digest mismatch for " + name);
                out.getFD().sync();
            }
            Files.move(staging.toPath(), dest.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            return dest;
        } finally {
            Files.deleteIfExists(staging.toPath());
        }
    }

    private static String copyDigest(InputStream in, FileOutputStream out) throws IOException {
        MessageDigest hash;
        try { hash = MessageDigest.getInstance("SHA-256"); }
        catch (NoSuchAlgorithmException e) { throw new AssertionError(e); }
        byte[] buf = new byte[128 * 1024];
        long size = 0;
        for (int n; (n = in.read(buf)) != -1;) {
            if (out != null) out.write(buf, 0, n);
            hash.update(buf, 0, n);
            size += n;
        }
        if (size == 0) throw new IOException("Empty software CPU asset");
        StringBuilder hex = new StringBuilder(64);
        for (byte b : hash.digest()) {
            hex.append(Character.forDigit((b & 0xf0) >>> 4, 16));
            hex.append(Character.forDigit(b & 15, 16));
        }
        return hex.toString();
    }
}
