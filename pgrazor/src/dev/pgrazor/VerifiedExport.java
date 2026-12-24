package dev.pgrazor;

import java.io.*;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.*;

/** A provider can accept writes but leave a truncated file. Verify after close, before publishing. */
final class VerifiedExport {
    private VerifiedExport() {}
    interface Body { void write(OutputStream stream) throws IOException; }
    interface Destination {
        OutputStream openWrite() throws IOException;
        InputStream openRead() throws IOException;
        default void publish() throws IOException {}
        boolean discard() throws IOException;
    }

    static long save(Destination dest, Body body) throws IOException {
        try {
            MessageDigest written = sha256(), saved = sha256();
            long count;
            try (OutputStream stream = dest.openWrite()) {
                if (stream == null) throw new IOException(I18n.t("ver_save_open"));
                Counted out = new Counted(new DigestOutputStream(stream, written));
                body.write(out);
                out.flush();
                count = out.count;
            }
            if (count == 0) throw new IOException(I18n.t("ver_save_empty"));
            long read = 0;
            try (InputStream in = dest.openRead()) {
                if (in == null) throw new IOException(I18n.t("ver_save_reopen"));
                byte[] buf = new byte[8192];
                int n;
                while ((n = in.read(buf)) != -1) {
                    read += n;
                    if (n == 0 || read > count) throw new IOException(I18n.t("ver_save_bad_size"));
                    saved.update(buf, 0, n);
                }
            }
            if (read != count || !MessageDigest.isEqual(written.digest(), saved.digest()))
                throw new IOException(I18n.t("ver_save_damaged"));
            dest.publish();
            return count;
        } catch (IOException | RuntimeException failure) {
            boolean removed = false;
            try { removed = dest.discard(); }
            catch (IOException | RuntimeException cleanup) { if (cleanup != failure) failure.addSuppressed(cleanup); }
            String reason = failure instanceof SecurityException ? I18n.t("ver_save_denied")
                    : failure instanceof IOException && failure.getMessage() != null ? failure.getMessage()
                    : I18n.t("ver_save_error");
            if (!removed) reason += I18n.t("ver_save_remains");
            throw new IOException(reason, failure);
        }
    }

    /** Root's fixed path may contain a working backup. Only replace it after verification. */
    static Destination local(File file) throws IOException {
        File temp = File.createTempFile("pgrazor-", ".tmp", file.getAbsoluteFile().getParentFile());
        return new Destination() {
            public OutputStream openWrite() throws IOException { return new FileOutputStream(temp); }
            public InputStream openRead() throws IOException { return new FileInputStream(temp); }
            public void publish() throws IOException {
                Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            }
            public boolean discard() { return temp.delete(); }
        };
    }

    private static MessageDigest sha256() {
        try { return MessageDigest.getInstance("SHA-256"); }
        catch (NoSuchAlgorithmException impossible) { throw new AssertionError(impossible); }
    }

    private static final class Counted extends FilterOutputStream {
        long count;
        Counted(OutputStream out) { super(out); }
        @Override public void write(int value) throws IOException { out.write(value); count++; }
        @Override public void write(byte[] bytes, int offset, int length) throws IOException {
            out.write(bytes, offset, length); count += length;
        }
    }
}
