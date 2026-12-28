package dev.pgrazor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.concurrent.ConcurrentHashMap;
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

    /** Remembers the last verified signature per path so a large pack is not re-hashed on every UI refresh. */
    private static final ConcurrentHashMap<String, String> SHA_CACHE = new ConcurrentHashMap<>();
    private static final Method EVENT = eventMethod();

    private static Method eventMethod() {
        try {
            return Class.forName("dev.pgrazor.Control").getMethod("event", String.class, String.class);
        } catch (Throwable unavailable) {
            return null;
        }
    }

    /** Logs to the PGRazor event log on Android and stays silent in host-JVM tests. */
    private static void log(String message) {
        Method event = EVENT;
        if (event == null) return;
        try { event.invoke(null, "pack-cache", message); } catch (Throwable ignored) {}
    }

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

    private static String signature(File file, String expected) {
        return file.length() + ":" + file.lastModified() + ":" + expected.trim().toLowerCase(Locale.US);
    }

    private static boolean sha256Verified(File file, String expected) {
        String key = file.getAbsolutePath();
        String signature = signature(file, expected);
        if (signature.equals(SHA_CACHE.get(key))) return true;
        SHA_CACHE.remove(key);
        try {
            if (!sha256(file).equalsIgnoreCase(expected.trim())) return false;
        } catch (IOException unreadable) {
            return false;
        }
        SHA_CACHE.put(key, signature);
        return true;
    }

    /** A cached or local pack must be a valid zip and, when a SHA-256 is set, match it. */
    boolean valid(File file, String expectedSha256) {
        if (!valid(file)) return false;
        String expected = expectedSha256 == null ? "" : expectedSha256.trim();
        if (expected.isEmpty()) return true;
        return sha256Verified(file, expected);
    }

    /** Drops remembered SHA-256 verifications for the cache, temp and local override paths. */
    void forgetVerification() {
        SHA_CACHE.remove(cached.getAbsolutePath());
        SHA_CACHE.remove(new File(cacheDir, cached.getName() + ".tmp").getAbsolutePath());
        if (override != null) SHA_CACHE.remove(override.getAbsolutePath());
        log("re-verifying cached and local pack SHA-256");
    }

    /** Host-test visibility for the memoized verification entries. */
    static boolean isVerificationCached(File file) {
        return file != null && SHA_CACHE.containsKey(file.getAbsolutePath());
    }

    String status(String expectedSha256) {
        return status(expectedSha256, false);
    }

    /**
     * Pack status. With forceReverify the memoized cached/override SHA-256 entries are evicted first,
     * so a manual re-check always re-hashes the files and cannot stay stale on Missing/Cached.
     */
    String status(String expectedSha256, boolean forceReverify) {
        if (forceReverify) forgetVerification();
        if (valid(cached, expectedSha256)) return STATUS_CACHED;
        if (valid(override, expectedSha256)) return STATUS_LOCAL;
        return STATUS_MISSING;
    }

    File resolve(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (valid(cached, expectedSha256)) {
            log("using cached pack " + cached.getName());
            return cached;
        }
        boolean overridePresent = override != null && override.isFile();
        if (valid(override, expectedSha256)) {
            log("using local override " + override.getAbsolutePath());
            return override;
        }
        if (overridePresent) {
            log(valid(override) ? "ignoring local override with SHA-256 mismatch: " + override.getAbsolutePath()
                    : "ignoring invalid local override: " + override.getAbsolutePath());
        }
        if (url == null || url.trim().isEmpty()) throw new IOException("No pack cached and no URL set");
        log("cached pack missing; downloading " + url.trim());
        return download(url.trim(), expectedSha256, downloader);
    }

    File sync(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (url == null || url.trim().isEmpty()) throw new IOException("Pack URL is empty");
        log("sync requested for " + cached.getName());
        return download(url.trim(), expectedSha256, downloader);
    }

    File download(String url, String expectedSha256, Downloader downloader) throws IOException {
        if (!cacheDir.isDirectory() && !cacheDir.mkdirs()) throw new IOException("Cannot create " + cacheDir);
        File temp = new File(cacheDir, cached.getName() + ".tmp");
        if (temp.exists() && !temp.delete()) throw new IOException("Cannot remove stale temporary pack");
        log("downloading " + cached.getName() + " from " + url);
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
                log("SHA-256 mismatch; removed temporary file for " + cached.getName());
                throw new IOException("SHA-256 mismatch for " + url);
            }
            if (!valid(temp)) {
                temp.delete();
                log("downloaded file is not a valid pack; removed temporary file for " + cached.getName());
                throw new IOException("Downloaded file is not a valid pack: " + url);
            }
            moveAtomically(temp, cached);
            String expected = expectedSha256 == null ? "" : expectedSha256.trim();
            if (!expected.isEmpty()) SHA_CACHE.put(cached.getAbsolutePath(), signature(cached, expected));
            log("pack cached at " + cached.getAbsolutePath() + " (" + cached.length() + " bytes)");
            return cached;
        } catch (IOException error) {
            if (out != null) try { out.close(); } catch (IOException ignored) {}
            if (in != null) try { in.close(); } catch (IOException ignored) {}
            if (temp.exists()) temp.delete();
            log("download failed: " + error.getMessage());
            throw error;
        }
    }

    private static void moveAtomically(File temp, File target) throws IOException {
        try {
            Files.move(temp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (AtomicMoveNotSupportedException unsupported) {
            log("atomic move unsupported; replacing " + target.getName() + " without it");
            Files.move(temp.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING);
        }
    }

    void clearCache() {
        boolean removed = false;
        if (cached.exists()) removed |= cached.delete();
        File temp = new File(cacheDir, cached.getName() + ".tmp");
        if (temp.exists()) { temp.delete(); removed = true; }
        // Evict both the cached and the local override verification entries so the next status
        // check re-hashes a fresh override at /sdcard/Download instead of trusting old signatures.
        SHA_CACHE.remove(cached.getAbsolutePath());
        SHA_CACHE.remove(temp.getAbsolutePath());
        if (override != null) SHA_CACHE.remove(override.getAbsolutePath());
        log(removed ? "cleared cached pack " + cached.getName() : "no cached pack to clear");
    }
}
