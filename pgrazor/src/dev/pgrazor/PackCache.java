package dev.pgrazor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Cache, local override and SHA-256 verified download resolver shared by the sprite and background
 * packs.  A pack is a zip whose {@code prefix + indexEntry} exists.  A download goes to a temporary
 * file, is verified (when a SHA-256 is set) and then replaced by an atomic move.
 */
final class PackCache {
    interface Downloader {
        InputStream open(String url) throws IOException;
    }

    static final Downloader HTTP = new Downloader() {
        @Override public InputStream open(String url) throws IOException {
            HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setConnectTimeout(15000);
            connection.setReadTimeout(120000);
            connection.setInstanceFollowRedirects(true);
            connection.setRequestProperty("User-Agent", "PGRazor-pack/1.0");
            int status = connection.getResponseCode();
            if (status < 200 || status >= 300) {
                connection.disconnect();
                throw new IOException("HTTP " + status + " from " + url);
            }
            return connection.getInputStream();
        }
    };

    static final String STATUS_CACHED = "Cached";
    static final String STATUS_LOCAL = "Local Override";
    static final String STATUS_MISSING = "Missing";

    private final File cacheDir;
    private final File cached;
    private final File override;
    private final String prefix;
    private final String indexEntry;

    PackCache(File cacheDir, String fileName, String prefix, String indexEntry, File override) {
        this.cacheDir = cacheDir;
        this.cached = new File(cacheDir, fileName);
        this.override = override;
        this.prefix = prefix == null ? "" : prefix;
        this.indexEntry = indexEntry;
    }

    File cachedFile() { return cached; }
    File overrideFile() { return override; }
    File cacheDir() { return cacheDir; }
    String prefix() { return prefix; }

    static String cleanRelative(String relative) {
        String clean = relative == null ? "" : relative.replace('\\', '/').trim();
        while (clean.startsWith("./")) clean = clean.substring(2);
        while (clean.startsWith("/")) clean = clean.substring(1);
        return clean;
    }

    /** Finds an entry with the pack prefix, also accepting archives without the prefix. */
    ZipEntry findEntry(ZipFile zip, String relative) {
        String clean = cleanRelative(relative);
        if (!prefix.isEmpty() && clean.startsWith(prefix)) clean = clean.substring(prefix.length());
        ZipEntry entry = zip.getEntry(prefix + clean);
        if (entry == null) entry = zip.getEntry(clean);
        return entry;
    }

    static byte[] readEntry(ZipFile zip, ZipEntry entry) throws IOException {
        InputStream in = zip.getInputStream(entry);
        try {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[16384];
            int read;
            while ((read = in.read(buffer)) > 0) out.write(buffer, 0, read);
            return out.toByteArray();
        } finally {
            in.close();
        }
    }

    boolean valid(File file) {
        if (file == null || !file.isFile() || file.length() == 0) return false;
        ZipFile zip = null;
        try {
            zip = new ZipFile(file);
            return findEntry(zip, indexEntry) != null;
        } catch (IOException invalid) {
            return false;
        } finally {
            if (zip != null) try { zip.close(); } catch (IOException ignored) {}
        }
    }

    static String sha256(File file) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (java.security.NoSuchAlgorithmException unavailable) {
            throw new IOException("SHA-256 unavailable", unavailable);
        }
        InputStream in = new FileInputStream(file);
        try {
            byte[] buffer = new byte[65536];
            int read;
            while ((read = in.read(buffer)) > 0) digest.update(buffer, 0, read);
        } finally {
            in.close();
        }
        StringBuilder hex = new StringBuilder();
        for (byte value : digest.digest()) hex.append(String.format(Locale.US, "%02x", value & 0xff));
        return hex.toString();
    }

    /** A blank expectation skips verification (the optional background pack); otherwise compare hex. */
    static boolean sha256Matches(File file, String expected) throws IOException {
        if (expected == null || expected.trim().isEmpty()) return true;
        return sha256(file).equalsIgnoreCase(expected.trim());
    }

    String status() {
        if (valid(cached)) return STATUS_CACHED;
        if (valid(override)) return STATUS_LOCAL;
        return STATUS_MISSING;
    }

    File resolve(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (valid(cached)) return cached;
        if (valid(override)) return override;
        if (url == null || url.trim().isEmpty()) throw new IOException("No pack cached and no URL set");
        return download(url.trim(), expectedSha256, downloader);
    }

    File sync(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (url == null || url.trim().isEmpty()) throw new IOException("Pack URL is empty");
        return download(url.trim(), expectedSha256, downloader);
    }

    File download(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (!cacheDir.isDirectory() && !cacheDir.mkdirs()) throw new IOException("Cannot create " + cacheDir);
        File temp = new File(cacheDir, cached.getName() + ".tmp");
        if (temp.exists() && !temp.delete()) throw new IOException("Cannot remove stale temporary pack");
        InputStream in = null;
        OutputStream out = null;
        try {
            in = (downloader == null ? HTTP : downloader).open(url);
            out = new FileOutputStream(temp);
            byte[] buffer = new byte[65536];
            int read;
            while ((read = in.read(buffer)) > 0) out.write(buffer, 0, read);
            out.flush();
            out.close();
            out = null;
            in.close();
            in = null;
            if (!sha256Matches(temp, expectedSha256)) {
                temp.delete();
                throw new IOException("SHA-256 mismatch for " + url);
            }
            if (!valid(temp)) {
                temp.delete();
                throw new IOException("Downloaded file is not a valid pack: " + url);
            }
            moveAtomically(temp, cached);
            return cached;
        } catch (IOException error) {
            if (out != null) try { out.close(); } catch (IOException ignored) {}
            if (in != null) try { in.close(); } catch (IOException ignored) {}
            if (temp.exists()) temp.delete();
            throw error;
        }
    }

    private static void moveAtomically(File temp, File target) throws IOException {
        try {
            Files.move(temp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (AtomicMoveNotSupportedException unsupported) {
            Files.move(temp.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
        }
    }

    void clearCache() {
        if (cached.exists()) cached.delete();
        File temp = new File(cacheDir, cached.getName() + ".tmp");
        if (temp.exists()) temp.delete();
    }
}
