package dev.pgrazor;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashSet;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Optional pgraz_backgrounds_pack.zip resolver.  It shares the sprite cache / local override /
 * release-URL + SHA-256 flow.  A blank SHA-256 is accepted while no background pack release
 * exists; without a cached pack the catalog is empty and the card falls back to a Theme gradient.
 */
final class CatchBackgroundResolver {
    static final String DEFAULT_RELEASE_URL =
            "https://github.com/Slumpz2460/PGRaz/releases/download/v0.3.31/pgraz_backgrounds_pack.zip";
    static final String DEFAULT_SHA256 = "";
    static final String FILE_NAME = "pgraz_backgrounds_pack.zip";
    static final String PREFIX = "pgraz_backgrounds_pack/";
    static final String CATALOG_ENTRY = "pgraz_backgrounds_pack/backgrounds.json";
    static final File DEFAULT_LOCAL_OVERRIDE = new File("/sdcard/Download/" + FILE_NAME);
    private static final String[] CATALOG_CANDIDATES = {"backgrounds.json", "background_catalog.json", "catalog.json"};
    private static final String[] IMAGE_DIRS = {"background_images/", "backgrounds/", "images/", ""};
    private static final String[] IMAGE_EXTENSIONS = {".png", ".jpg", ".jpeg", ".webp"};

    private final PackCache pack;
    private final String url, sha256;
    private final PackCache.Downloader downloader;

    CatchBackgroundResolver(File cacheDir, File localOverride, String url, String sha256,
                            PackCache.Downloader downloader) {
        this.pack = new PackCache(cacheDir, FILE_NAME, PREFIX, CATALOG_ENTRY,
                localOverride == null ? DEFAULT_LOCAL_OVERRIDE : localOverride);
        this.url = url == null ? "" : url.trim();
        this.sha256 = sha256 == null ? "" : sha256.trim();
        this.downloader = downloader == null ? PackCache.HTTP : downloader;
    }

    static CatchBackgroundResolver forApp(File filesDir) {
        return new CatchBackgroundResolver(new File(filesDir, "backgrounds"), DEFAULT_LOCAL_OVERRIDE,
                DEFAULT_RELEASE_URL, DEFAULT_SHA256, PackCache.HTTP);
    }

    File resolvePack() throws IOException {
        return pack.resolve(url, sha256, downloader);
    }

    File sync() throws IOException {
        if (url.isEmpty()) throw new IOException("Background pack URL is empty");
        return pack.sync(url, sha256, downloader);
    }

    String status() { return pack.status(sha256); }
    String status(boolean forceReverify) { return pack.status(sha256, forceReverify); }
    void forgetVerification() { pack.forgetVerification(); }
    void clearCache() { pack.clearCache(); }

    private File availablePack() {
        if (pack.valid(pack.cachedFile(), sha256)) return pack.cachedFile();
        if (pack.valid(pack.overrideFile(), sha256)) return pack.overrideFile();
        return null;
    }

    private String catalogText(File packFile) throws IOException {
        ZipFile zip = new ZipFile(packFile);
        try {
            for (String candidate : CATALOG_CANDIDATES) {
                ZipEntry entry = pack.findEntry(zip, candidate);
                if (entry != null) return new String(PackCache.readEntry(zip, entry), StandardCharsets.UTF_8);
            }
            return null;
        } finally {
            zip.close();
        }
    }

    /** Catalog from the cached or local override pack only; never touches the network. */
    BackgroundCatalog catalog() {
        File file = availablePack();
        if (file == null) return BackgroundCatalog.empty();
        try {
            String text = catalogText(file);
            return text == null ? BackgroundCatalog.empty() : BackgroundCatalog.parse(text);
        } catch (IOException unreadable) {
            return BackgroundCatalog.empty();
        }
    }

    /** Reads the background image bytes from the cached/override pack, or null when absent. */
    byte[] image(String backgroundId) {
        String id = BackgroundCatalog.normalizeId(backgroundId);
        if (id.isEmpty()) return null;
        File file = availablePack();
        if (file == null) return null;
        String catalogImage = "";
        BackgroundCatalog.Entry entry = catalog().lookup(id);
        if (entry != null) catalogImage = entry.image;
        Set<String> candidates = new LinkedHashSet<>();
        if (!catalogImage.isEmpty()) {
            String clean = PackCache.cleanRelative(catalogImage);
            for (String directory : IMAGE_DIRS) candidates.add(directory + clean);
        }
        for (String directory : IMAGE_DIRS) {
            for (String extension : IMAGE_EXTENSIONS) candidates.add(directory + id + extension);
        }
        ZipFile zip = null;
        try {
            zip = new ZipFile(file);
            for (String candidate : candidates) {
                ZipEntry zipEntry = pack.findEntry(zip, candidate);
                if (zipEntry != null) return PackCache.readEntry(zip, zipEntry);
            }
            // Last chance: any entry whose base name starts with the background id.
            java.util.Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry zipEntry = entries.nextElement();
                String name = zipEntry.getName().toLowerCase(Locale.US);
                if (name.endsWith("/")) continue;
                int slash = name.lastIndexOf('/');
                String base = slash >= 0 ? name.substring(slash + 1) : name;
                if (base.startsWith(id + ".")) return PackCache.readEntry(zip, zipEntry);
            }
        } catch (IOException unreadable) {
            return null;
        } finally {
            if (zip != null) try { zip.close(); } catch (IOException ignored) {}
        }
        return null;
    }
}
