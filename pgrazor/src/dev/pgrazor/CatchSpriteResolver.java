package dev.pgrazor;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Sprite lookup over pgraz_sprites_pack.zip.  Resolution order: app cache
 * (filesDir/sprites/pgraz_sprites_pack.zip), local override (/sdcard/Download/...), then the
 * release URL with SHA-256 verification and an atomic rename.  The pack prefix is handled both
 * with and without "pgraz_sprites_pack/" so archives with or without the wrapper work.
 */
final class CatchSpriteResolver {
    static final String DEFAULT_RELEASE_URL =
            "https://github.com/Slumpz2460/PGRaz/releases/download/v0.3.31/pgraz_sprites_pack.zip";
    static final String DEFAULT_SHA256 =
            "9cbb5ce1c922d570682244fab49060171b8f67aea706b6ea0b7399dd8eecba35";
    static final String FILE_NAME = "pgraz_sprites_pack.zip";
    static final String PREFIX = "pgraz_sprites_pack/";
    static final String INDEX_ENTRY = "pgraz_sprites_pack/sprite_index.json";
    static final String MANIFEST_ENTRY = "pgraz_sprites_pack/manifest.json";
    static final File DEFAULT_LOCAL_OVERRIDE = new File("/sdcard/Download/" + FILE_NAME);

    static final class Sprite {
        final String file, rawFile, title, form, costume;
        final int dex;
        final boolean female, shiny;

        Sprite(String file, String rawFile, String title, int dex, String form, String costume,
               boolean female, boolean shiny) {
            this.file = file;
            this.rawFile = rawFile;
            this.title = title;
            this.dex = dex;
            this.form = form;
            this.costume = costume;
            this.female = female;
            this.shiny = shiny;
        }
    }

    private final PackCache pack;
    private final String url, sha256;
    private final PackCache.Downloader downloader;

    CatchSpriteResolver(File cacheDir, File localOverride, String url, String sha256,
                        PackCache.Downloader downloader) {
        this.pack = new PackCache(cacheDir, FILE_NAME, PREFIX, INDEX_ENTRY,
                localOverride == null ? DEFAULT_LOCAL_OVERRIDE : localOverride);
        this.url = url == null || url.trim().isEmpty() ? DEFAULT_RELEASE_URL : url.trim();
        this.sha256 = sha256 == null || sha256.trim().isEmpty() ? DEFAULT_SHA256 : sha256.trim();
        this.downloader = downloader == null ? PackCache.HTTP : downloader;
    }

    static CatchSpriteResolver forApp(File filesDir) {
        return new CatchSpriteResolver(new File(filesDir, "sprites"), DEFAULT_LOCAL_OVERRIDE,
                DEFAULT_RELEASE_URL, DEFAULT_SHA256, PackCache.HTTP);
    }

    File resolvePack() throws IOException { return pack.resolve(url, sha256, downloader); }
    File sync() throws IOException { return pack.sync(url, sha256, downloader); }
    String status() { return pack.status(sha256); }
    String status(boolean forceReverify) { return pack.status(sha256, forceReverify); }
    void forgetVerification() { pack.forgetVerification(); }
    void clearCache() { pack.clearCache(); }
    File cachedFile() { return pack.cachedFile(); }
    File overrideFile() { return pack.overrideFile(); }

    private JSONObject zipJson(File packFile, String relative) throws IOException {
        ZipFile zip = new ZipFile(packFile);
        try {
            ZipEntry entry = pack.findEntry(zip, relative);
            if (entry == null) return null;
            try {
                return new JSONObject(new String(PackCache.readEntry(zip, entry), StandardCharsets.UTF_8));
            } catch (org.json.JSONException malformed) {
                throw new IOException("Invalid JSON in sprite pack: " + relative, malformed);
            }
        } finally {
            zip.close();
        }
    }

    JSONObject readIndex() throws IOException { return readIndex(resolvePack()); }

    JSONObject readIndex(File packFile) throws IOException {
        JSONObject index = zipJson(packFile, "sprite_index.json");
        if (index == null) throw new IOException("sprite_index.json is missing from the sprite pack");
        return index;
    }

    JSONObject readManifest() throws IOException { return readManifest(resolvePack()); }

    JSONObject readManifest(File packFile) throws IOException {
        JSONObject manifest = zipJson(packFile, "manifest.json");
        return manifest == null ? new JSONObject() : manifest;
    }

    Sprite resolve(int dex, String form, String costume, boolean female, boolean shiny) throws IOException {
        return resolve(readIndex(), dex, form, costume, female, shiny);
    }

    static Sprite resolve(JSONObject index, int dex, String form, String costume, boolean female, boolean shiny) {
        if (index == null || dex <= 0) return null;
        JSONObject byKey = index.optJSONObject("by_key");
        if (byKey != null) {
            for (String key : candidateKeys(dex, form, costume, female, shiny)) {
                JSONArray list = byKey.optJSONArray(key);
                Sprite sprite = pick(list, female);
                if (sprite != null) return sprite;
            }
        }
        JSONObject byDex = index.optJSONObject("by_dex");
        if (byDex != null) {
            JSONArray list = byDex.optJSONArray(String.valueOf(dex));
            if (list != null) {
                Sprite fallback = null;
                for (int i = 0; i < list.length(); i++) {
                    Sprite sprite = toSprite(list.optJSONObject(i));
                    if (sprite == null) continue;
                    if (sprite.shiny == shiny && eqToken(sprite.form, form) && eqToken(sprite.costume, costume)) {
                        if (sprite.female == female) return sprite;
                        if (fallback == null) fallback = sprite;
                    }
                }
                if (fallback != null) return fallback;
            }
        }
        return null;
    }

    static List<String> candidateKeys(int dex, String form, String costume, boolean female, boolean shiny) {
        String f = token(form), c = token(costume);
        Set<String> keys = new LinkedHashSet<>();
        List<String> variants = shiny ? Arrays.asList("shiny", "base") : Collections.singletonList("base");
        for (String variant : variants) {
            if (f != null && c != null) keys.add(dex + "_form_" + f + "_costume_" + c + "_" + variant);
            if (c != null) keys.add(dex + "_costume_" + c + "_" + variant);
            if (f != null) {
                keys.add(dex + "_form_" + f + "_" + variant);
                keys.add(dex + "_form_" + f + "_costume_" + f + "_" + variant);
            }
            if (female) keys.add(dex + "_f_" + variant);
            keys.add(dex + "_" + variant);
        }
        return new ArrayList<>(keys);
    }

    private static Sprite pick(JSONArray list, boolean female) {
        if (list == null) return null;
        Sprite fallback = null;
        for (int i = 0; i < list.length(); i++) {
            Sprite sprite = toSprite(list.optJSONObject(i));
            if (sprite == null) continue;
            if (sprite.female == female) return sprite;
            if (fallback == null) fallback = sprite;
        }
        return fallback;
    }

    private static Sprite toSprite(JSONObject item) {
        if (item == null) return null;
        String file = item.optString("file", "").trim();
        if (file.isEmpty()) return null;
        return new Sprite(file, item.optString("raw_file", ""), item.optString("title", ""),
                item.optInt("dex", 0), item.isNull("form") ? null : item.optString("form", null),
                item.isNull("costume") ? null : item.optString("costume", null),
                item.optBoolean("female", false), item.optBoolean("shiny", false));
    }

    static String token(String value) {
        if (value == null) return null;
        String text = value.trim().toLowerCase(Locale.US).replace(' ', '_');
        if (text.isEmpty() || "0".equals(text) || "none".equals(text) || "null".equals(text)) return null;
        return text;
    }

    private static boolean eqToken(String left, String right) {
        String a = token(left), b = token(right);
        return a == null ? b == null : a.equals(b);
    }

    byte[] readSprite(Sprite sprite) throws IOException {
        if (sprite == null || sprite.file == null) throw new IOException("No sprite selected");
        ZipFile zip = new ZipFile(resolvePack());
        try {
            ZipEntry entry = pack.findEntry(zip, sprite.file);
            if (entry == null) throw new IOException("Sprite missing from pack: " + sprite.file);
            return PackCache.readEntry(zip, entry);
        } finally {
            zip.close();
        }
    }
}
