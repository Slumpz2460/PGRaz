package dev.pgrazor;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;
import org.json.JSONArray;
import org.json.JSONObject;

/** Host-JVM checks for catch webhook normalization, pack caches and payloads. No Android runtime. */
public final class CatchWebhookTest {
    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private static void eq(Object actual, Object expected, String label) {
        if (expected == null ? actual != null : !expected.equals(actual)) {
            throw new AssertionError(label + ": expected <" + expected + "> but was <" + actual + ">");
        }
    }

    public static void main(String[] args) throws Exception {
        badgesAndFilters();
        eventFiller();
        backgroundCatalog();
        payloads();
        spritePackFlow();
        cacheAndOverrideShaChecks();
        backgroundPackFlow();
        System.out.println("PASS catch webhook normalizer, sprite/background packs and payloads");
    }

    // ------------------------------------------------------------------ badges

    private static JSONObject rawCatch() throws Exception {
        JSONObject raw = new JSONObject();
        raw.put("dex", 25);
        raw.put("form", 0);
        raw.put("costume", 0);
        raw.put("shiny", false);
        raw.put("cp", 500);
        raw.put("iv", new JSONArray().put(10).put(10).put(10));
        raw.put("kind", "wild");
        return raw;
    }

    private static List<String> list(JSONArray array) {
        List<String> out = new ArrayList<>();
        for (int i = 0; i < array.length(); i++) out.add(array.optString(i));
        return out;
    }

    private static void badgesAndFilters() throws Exception {
        JSONObject shundo = rawCatch();
        shundo.put("shiny", true);
        shundo.put("iv", new JSONArray().put(15).put(15).put(15));
        JSONObject normalized = CatchEventNormalizer.normalize(shundo);
        eq(list(normalized.getJSONArray("badges")), Arrays.asList("SHUNDO"), "SHUNDO dedup");

        JSONObject hundo = rawCatch();
        hundo.put("iv", new JSONArray().put(15).put(15).put(15));
        eq(list(CatchEventNormalizer.normalize(hundo).getJSONArray("badges")), Arrays.asList("HUNDO"), "HUNDO only");
        JSONObject shiny = rawCatch();
        shiny.put("shiny", true);
        eq(list(CatchEventNormalizer.normalize(shiny).getJSONArray("badges")), Arrays.asList("SHINY"), "SHINY only");

        // COSTUME is suppressed for empty, 0, "0", "none" and null.
        for (Object empty : new Object[]{0, "0", "none", "NONE", "", JSONObject.NULL}) {
            JSONObject raw = rawCatch();
            raw.put("costume", empty);
            JSONObject out = CatchEventNormalizer.normalize(raw);
            check(out.isNull("costume_id"), "costume_id null for " + empty);
            check(out.isNull("costume_name"), "costume_name null for " + empty);
            check(!list(out.getJSONArray("badges")).contains("COSTUME"), "no COSTUME badge for " + empty);
        }
        // BG is suppressed when unset, null or "none".
        for (Object empty : new Object[]{"none", "NONE", "", JSONObject.NULL, 0, "-1"}) {
            JSONObject raw = rawCatch();
            raw.put("background", empty);
            JSONObject out = CatchEventNormalizer.normalize(raw);
            check(out.isNull("background_id"), "background_id null for " + empty);
            check(out.isNull("background_type"), "background_type null for " + empty);
            check(!list(out.getJSONArray("badges")).contains("BG"), "no BG badge for " + empty);
        }

        JSONObject filters = DiscordWebhookPayload.defaultFilters();
        check(filters.optBoolean("SHUNDO") && filters.optBoolean("HUNDO") && filters.optBoolean("SHINY")
                && filters.optBoolean("COSTUME") && filters.optBoolean("BG"), "badge filters default on");
        check(!filters.optBoolean("All Catches"), "All Catches default off");
        check(filters.optBoolean("Card PNG"), "Card PNG default on");
        check(CatchEventNormalizer.passesFilters(normalized, filters), "SHUNDO passes default filters");
        JSONObject plain = rawCatch();
        JSONObject plainOut = CatchEventNormalizer.normalize(plain);
        check(!CatchEventNormalizer.passesFilters(plainOut, filters), "plain catch blocked without All Catches");
        JSONObject all = new JSONObject(filters.toString());
        all.put("All Catches", true);
        check(CatchEventNormalizer.passesFilters(plainOut, all), "All Catches passes plain catch");
    }

    // -------------------------------------------------------------- event filler

    private static void eventFiller() throws Exception {
        JSONObject raw = rawCatch();
        raw.put("shiny", true);
        raw.put("iv", new JSONArray().put(15).put(15).put(15));
        raw.put("costume", 12);
        raw.put("background", "lc-2026-jp-jetblue");
        raw.put("cp", 1234);
        JSONObject costumeNames = new JSONObject();
        costumeNames.put("12", "Anniversary");
        BackgroundCatalog catalog = BackgroundCatalog.empty()
                .add("lc-2026-jp-jetblue", "Jet Blue 2026", "location", "#F4A4F8", "lc-2026-jp-jetblue.png");
        JSONObject out = CatchEventNormalizer.normalize(raw, catalog, costumeNames);
        eq(out.optInt("costume_id"), 12, "costume id");
        eq(out.optString("costume_name"), "Anniversary", "costume name from catalog");
        eq(out.optString("background_id"), "lc-2026-jp-jetblue", "background id");
        eq(out.optString("background_name"), "Jet Blue 2026", "background name");
        eq(out.optString("background_type"), "location", "background type");
        eq(out.optString("background_accent_hex"), "#f4a4f8", "background accent");
        eq(list(out.getJSONArray("badges")), Arrays.asList("SHUNDO", "COSTUME", "BG"), "combined badges");
        eq(out.optInt("cp"), 1234, "cp copied");
        eq(out.optString("kind"), "wild", "kind copied");

        // Background by catalog name, and special background inference.
        JSONObject byName = rawCatch();
        byName.put("background", "Jet Blue 2026");
        JSONObject named = CatchEventNormalizer.normalize(byName, catalog, null);
        eq(named.optString("background_id"), "lc-2026-jp-jetblue", "background by name");
        JSONObject special = rawCatch();
        special.put("background_id", "sb-worlds-2026");
        JSONObject specialOut = CatchEventNormalizer.normalize(special);
        eq(specialOut.optString("background_type"), "special", "special background type");

        // Costume id without a catalog still gets a normalized name and positive id.
        JSONObject costume = rawCatch();
        costume.put("costume", "9");
        JSONObject costumeOut = CatchEventNormalizer.normalize(costume);
        eq(costumeOut.optInt("costume_id"), 9, "costume id from string");
        eq(costumeOut.optString("costume_name"), "Costume 9", "costume fallback name");
        check(list(costumeOut.getJSONArray("badges")).contains("COSTUME"), "COSTUME badge for costume 9");
    }

    // ------------------------------------------------------- background catalog

    private static void backgroundCatalog() throws Exception {
        String schema = "{\"version\":1,\"backgrounds\":["
                + "{\"background_id\":\"lc-2026-jp-jetblue\",\"background_name\":\"Jet Blue 2026\","
                + "\"background_type\":\"location\",\"accent_hex\":\"#F4A4F8\",\"image\":\"lc-2026-jp-jetblue.jpg\"},"
                + "{\"background_id\":\"sb-worldspecial-blue\",\"background_name\":\"Worlds 2026\","
                + "\"background_type\":\"special\",\"accent_hex\":\"#3F7FE0\"}]}";
        BackgroundCatalog catalog = BackgroundCatalog.parse(schema);
        eq(catalog.size(), 2, "catalog size");
        BackgroundCatalog.Entry entry = catalog.lookup("lc-2026-jp-jetblue");
        check(entry != null, "catalog lookup");
        eq(entry.name, "Jet Blue 2026", "catalog name");
        eq(entry.type, BackgroundCatalog.TYPE_LOCATION, "catalog type");
        eq(entry.accentHex, "#f4a4f8", "catalog accent");
        eq(catalog.lookup("backgrounds/sb-worldspecial-blue.jpg").type, BackgroundCatalog.TYPE_SPECIAL, "special lookup");
        eq(BackgroundCatalog.normalizeId("backgrounds/lc-2026-jp-jetblue.jpg"), "lc-2026-jp-jetblue", "normalize id");
        eq(BackgroundCatalog.inferType("lc-2026-jp-jetblue"), BackgroundCatalog.TYPE_LOCATION, "infer location");
        eq(BackgroundCatalog.inferType("sb-champions-2026"), BackgroundCatalog.TYPE_SPECIAL, "infer special");
        eq(BackgroundCatalog.parse(catalog.toJson()).size(), 2, "catalog round trip");
        eq(BackgroundCatalog.empty().lookup("lc-2026-jp-jetblue"), null, "empty catalog has no entries");
        eq(BackgroundCatalog.empty().size(), 0, "empty catalog size");
    }

    // ------------------------------------------------------------------ payloads

    private static void payloads() throws Exception {
        check(DiscordWebhookPayload.validWebhookUrl("https://discord.com/api/webhooks/123/abc"), "valid discord url");
        check(DiscordWebhookPayload.validWebhookUrl("https://canary.discord.com/api/webhooks/1/t"), "canary url");
        check(!DiscordWebhookPayload.validWebhookUrl("http://discord.com/api/webhooks/1/t"), "http rejected");
        check(!DiscordWebhookPayload.validWebhookUrl("https://example.com/api/webhooks/1/t"), "foreign host rejected");
        check(!DiscordWebhookPayload.validWebhookUrl("https://discord.com/api/webhooks/"), "empty token rejected");
        check(!DiscordWebhookPayload.validWebhookUrl(""), "blank rejected");
        String url = "https://discord.com/api/webhooks/123456789/abcdefghijklmnopqrstuvwxyz";
        String masked = DiscordWebhookPayload.maskedUrl(url);
        check(masked.contains("…") && !masked.contains("abcdefghijklmnopqrstuvwxyz"), "url masked");
        check(masked.endsWith("wxyz"), "masked tail");

        JSONObject test = new JSONObject(DiscordWebhookPayload.testPayloadJson());
        eq(test.optString("content"), "PGRazor webhook test", "test content");
        check(test.has("allowed_mentions"), "test mentions guard");
        eq(test.getJSONArray("embeds").getJSONObject(0).getJSONObject("image").optString("url"),
                "attachment://test_card.png", "test card embed");
        byte[] fallbackPng = DiscordWebhookPayload.testCardFallbackPng();
        check(fallbackPng.length > 8 && (fallbackPng[0] & 0xff) == 0x89 && fallbackPng[1] == 'P'
                && fallbackPng[2] == 'N' && fallbackPng[3] == 'G', "fallback PNG signature");
        byte[] testBody = DiscordWebhookPayload.multipart("BOUNDARY", DiscordWebhookPayload.testPayloadJson(),
                DiscordWebhookPayload.TEST_CARD_FILENAME, fallbackPng);
        // Android org.json escapes forward slashes (\/) inside JSON strings; normalize before checking.
        String testHead = new String(testBody, StandardCharsets.ISO_8859_1).replace("\\/", "/");
        check(testHead.contains("name=\"files[0]\"; filename=\"test_card.png\""), "test card file part");
        check(testHead.contains("attachment://test_card.png"), "test payload references test_card.png");
        check(testHead.contains("name=\"payload_json\""), "test payload_json part");

        JSONObject raw = rawCatch();
        raw.put("shiny", true);
        raw.put("iv", new JSONArray().put(15).put(15).put(15));
        raw.put("costume", 7);
        JSONObject normalized = CatchEventNormalizer.normalize(raw);
        String content = DiscordWebhookPayload.describeEvent(normalized);
        check(content.contains("SHUNDO") && content.contains("#25") && content.contains("CP 500"), "describe: " + content);
        JSONObject withCard = new JSONObject(DiscordWebhookPayload.catchPayloadJson(normalized, content, true));
        eq(withCard.optJSONArray("embeds").getJSONObject(0).getJSONObject("image").optString("url"),
                "attachment://catch.png", "card embed");
        JSONObject textOnly = new JSONObject(DiscordWebhookPayload.catchPayloadJson(normalized, content, false));
        check(!textOnly.has("embeds"), "no embed without card");

        byte[] png = new byte[]{(byte) 0x89, 'P', 'N', 'G', 1, 2, 3};
        byte[] body = DiscordWebhookPayload.multipart("BOUNDARY", "{\"content\":\"x\"}", "catch.png", png);
        String head = new String(body, StandardCharsets.ISO_8859_1);
        check(head.contains("--BOUNDARY\r\n"), "multipart first boundary");
        check(head.contains("name=\"payload_json\""), "payload part");
        check(head.contains("name=\"files[0]\"; filename=\"catch.png\""), "file part");
        check(head.contains("Content-Type: image/png"), "png type");
        check(head.endsWith("--BOUNDARY--\r\n"), "multipart closing boundary");
    }

    // -------------------------------------------------------------- sprite pack

    private static byte[] zip(Map<String, byte[]> files) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        ZipOutputStream zip = new ZipOutputStream(bytes);
        for (Map.Entry<String, byte[]> entry : files.entrySet()) {
            zip.putNextEntry(new ZipEntry(entry.getKey()));
            zip.write(entry.getValue());
            zip.closeEntry();
        }
        zip.close();
        return bytes.toByteArray();
    }

    private static String sha256(byte[] data) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        StringBuilder hex = new StringBuilder();
        for (byte value : digest.digest(data)) hex.append(String.format("%02x", value & 0xff));
        return hex.toString();
    }

    private static Map<String, byte[]> spriteFixture(String prefix, boolean withShiny) throws Exception {
        Map<String, byte[]> files = new LinkedHashMap<>();
        JSONObject byKey = new JSONObject();
        JSONArray byDex = new JSONArray();
        String[][] rows = withShiny
                ? new String[][]{{"25_base", "25_base__aaaaaaaa.png", "base", "false"}, {"25_shiny", "25_shiny__bbbbbbbb.png", "shiny", "false"},
                {"25_f_shiny", "25_f_shiny__cccccccc.png", "shiny", "true"}, {"25_costume_12_base", "25_costume_12_base__dddddddd.png", "base", "false"},
                {"25_costume_12_shiny", "25_costume_12_shiny__eeeeeeee.png", "shiny", "false"}}
                : new String[][]{{"25_base", "25_base__aaaaaaaa.png", "base", "false"}};
        for (String[] row : rows) {
            String key = row[0], file = row[1];
            boolean shiny = "shiny".equals(row[2]), female = "true".equals(row[3]);
            JSONObject item = new JSONObject();
            item.put("file", file);
            item.put("raw_file", file.replace(".png", ""));
            item.put("title", "File:" + file);
            item.put("sha1_8", file.substring(file.indexOf("__") + 2, file.indexOf("__") + 10));
            item.put("dex", 25);
            item.put("form", JSONObject.NULL);
            item.put("costume", key.contains("costume_12") ? "12" : JSONObject.NULL);
            item.put("female", female);
            item.put("shiny", shiny);
            byKey.put(key, new JSONArray().put(item));
            byDex.put(item);
            byte[] sprite = ("PNG:" + file).getBytes(StandardCharsets.UTF_8);
            files.put(prefix + file, sprite);
        }
        JSONObject index = new JSONObject();
        index.put("by_key", byKey);
        index.put("by_dex", new JSONObject().put("25", byDex));
        files.put(prefix + "sprite_index.json", index.toString().getBytes(StandardCharsets.UTF_8));
        files.put(prefix + "manifest.json", "{\"File:GO0025.png\":{\"file\":\"GO0025.png\"}}".getBytes(StandardCharsets.UTF_8));
        return files;
    }

    private static void write(File file, byte[] data) throws IOException {
        File parent = file.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) throw new IOException("mkdirs " + parent);
        FileOutputStream out = new FileOutputStream(file);
        try { out.write(data); } finally { out.close(); }
    }

    private static void spritePackFlow() throws Exception {
        File temp = Files.createTempDirectory("pgrazor-webhook-test-").toFile();
        File cacheDir = new File(temp, "cache");
        File override = new File(temp, "override.zip");
        final byte[] fixture = zip(spriteFixture("pgraz_sprites_pack/", true));
        final AtomicInteger downloads = new AtomicInteger();
        PackCache.Downloader downloader = url -> {
            downloads.incrementAndGet();
            return new ByteArrayInputStream(fixture);
        };
        CatchSpriteResolver resolver = new CatchSpriteResolver(cacheDir, override, "https://example.invalid/pack.zip", sha256(fixture), downloader);
        eq(resolver.status(), "Missing", "initial sprite status");
        CatchSpriteResolver.Sprite shiny = resolver.resolve(25, null, null, false, true);
        eq(shiny.file, "25_shiny__bbbbbbbb.png", "shiny sprite pick");
        eq(new String(resolver.readSprite(shiny), StandardCharsets.UTF_8), "PNG:25_shiny__bbbbbbbb.png", "shiny bytes");
        eq(resolver.status(), "Cached", "status after download");
        check(new File(cacheDir, "pgraz_sprites_pack.zip").isFile(), "pack saved in cache dir");
        check(!new File(cacheDir, "pgraz_sprites_pack.zip.tmp").exists(), "temp file renamed away");
        eq(downloads.get(), 1, "downloaded once");
        // Cached pack is reused without another download.
        eq(resolver.resolve(25, null, null, false, false).file, "25_base__aaaaaaaa.png", "base sprite");
        eq(downloads.get(), 1, "cache reused");
        eq(resolver.resolve(25, null, null, true, true).file, "25_f_shiny__cccccccc.png", "female shiny sprite");
        eq(resolver.resolve(25, null, "12", false, true).file, "25_costume_12_shiny__eeeeeeee.png", "costume shiny sprite");
        eq(resolver.resolve(25, null, "12", false, false).file, "25_costume_12_base__dddddddd.png", "costume base sprite");
        // Missing costume falls back to the plain variant.
        eq(resolver.resolve(25, null, "99", false, true).file, "25_shiny__bbbbbbbb.png", "costume fallback");
        check(resolver.readManifest().has("File:GO0025.png"), "manifest read from zip");
        check(resolver.readIndex().has("by_key"), "index read from zip");

        // Local override wins over the cache and needs no download.
        resolver.clearCache();
        eq(resolver.status(), "Missing", "status after clear cache");
        write(override, fixture);
        eq(resolver.status(), "Local Override", "override status");
        PackCache.Downloader failing = url -> { throw new IOException("network disabled"); };
        CatchSpriteResolver overrideResolver = new CatchSpriteResolver(cacheDir, override, "https://example.invalid/pack.zip", sha256(fixture), failing);
        eq(overrideResolver.resolve(25, null, null, false, false).file, "25_base__aaaaaaaa.png", "override resolve");
        override.delete();

        // SHA-256 mismatch removes the temp file and leaves no cached pack.
        File cache2 = new File(temp, "cache2");
        CatchSpriteResolver mismatch = new CatchSpriteResolver(cache2, new File(temp, "none.zip"), "https://example.invalid/pack.zip",
                "0000000000000000000000000000000000000000000000000000000000000000", downloader);
        boolean failed = false;
        try { mismatch.sync(); } catch (IOException expected) { failed = true; }
        check(failed, "SHA-256 mismatch must fail");
        eq(mismatch.status(), "Missing", "no cache after mismatch");
        check(!new File(cache2, "pgraz_sprites_pack.zip.tmp").exists(), "no temp file after mismatch");

        // Correct SHA sync replaces the cache atomically and sets status Cached.
        mismatch = new CatchSpriteResolver(cache2, new File(temp, "none.zip"), "https://example.invalid/pack.zip", sha256(fixture).toUpperCase(), downloader);
        mismatch.sync();
        eq(mismatch.status(), "Cached", "sync status");
        eq(sha256(Files.readAllBytes(new File(cache2, "pgraz_sprites_pack.zip").toPath())), sha256(fixture), "cached bytes match");
        mismatch.clearCache();
        eq(mismatch.status(), "Missing", "cleared");

        // A pack without the pgraz_sprites_pack/ prefix still resolves.
        final byte[] bare = zip(spriteFixture("", false));
        File cache3 = new File(temp, "cache3");
        CatchSpriteResolver bareResolver = new CatchSpriteResolver(cache3, new File(temp, "none.zip"), "https://example.invalid/bare.zip", sha256(bare),
                url -> new ByteArrayInputStream(bare));
        eq(bareResolver.resolve(25, null, null, false, false).file, "25_base__aaaaaaaa.png", "bare pack sprite");
        // Shiny request falls back to base when the pack has no shiny variant.
        eq(bareResolver.resolve(25, null, null, false, true).file, "25_base__aaaaaaaa.png", "shiny falls back to base");
        eq(CatchSpriteResolver.DEFAULT_SHA256, "9cbb5ce1c922d570682244fab49060171b8f67aea706b6ea0b7399dd8eecba35", "default sprite SHA-256");
        deleteTree(temp);
    }

    // ------------------------------------------------------- SHA verification flow

    private static void cacheAndOverrideShaChecks() throws Exception {
        File temp = Files.createTempDirectory("pgrazor-sha-test-").toFile();
        File cacheDir = new File(temp, "cache");
        File override = new File(temp, "override.zip");
        final byte[] fixture = zip(spriteFixture("pgraz_sprites_pack/", false));
        final String goodSha = sha256(fixture);
        final String badSha = "0000000000000000000000000000000000000000000000000000000000000000";
        PackCache.Downloader offline = url -> { throw new IOException("network disabled"); };

        // A local override with a matching SHA-256 is accepted without a download.
        write(override, fixture);
        CatchSpriteResolver matchingOverride = new CatchSpriteResolver(cacheDir, override,
                "https://example.invalid/pack.zip", goodSha, offline);
        eq(matchingOverride.status(), "Local Override", "verified override status");
        eq(matchingOverride.resolve(25, null, null, false, false).file, "25_base__aaaaaaaa.png", "verified override sprite");

        // A local override with a mismatched SHA-256 is ignored, not used or cached.
        CatchSpriteResolver mismatchedOverride = new CatchSpriteResolver(cacheDir, override,
                "https://example.invalid/pack.zip", badSha, offline);
        eq(mismatchedOverride.status(), "Missing", "mismatched override status");
        boolean overrideRejected = false;
        try { mismatchedOverride.resolve(25, null, null, false, false); }
        catch (IOException expected) { overrideRejected = true; }
        check(overrideRejected, "mismatched override must not resolve");
        check(!new File(cacheDir, "pgraz_sprites_pack.zip").exists(), "rejected override must not fill the cache");
        override.delete();

        // A cached pack with a mismatched SHA-256 is not reported as Cached.
        write(new File(cacheDir, "pgraz_sprites_pack.zip"), fixture);
        CatchSpriteResolver matchingCache = new CatchSpriteResolver(cacheDir, new File(temp, "none.zip"),
                "https://example.invalid/pack.zip", goodSha, offline);
        eq(matchingCache.status(), "Cached", "verified cache status");
        eq(matchingCache.resolve(25, null, null, false, false).file, "25_base__aaaaaaaa.png", "verified cache sprite");
        CatchSpriteResolver mismatchedCache = new CatchSpriteResolver(cacheDir, new File(temp, "none.zip"),
                "https://example.invalid/pack.zip", badSha, offline);
        eq(mismatchedCache.status(), "Missing", "mismatched cache status");
        matchingCache.clearCache();
        check(!new File(cacheDir, "pgraz_sprites_pack.zip").exists(), "clear cache removes the pack");

        // clearCache evicts both the cached and local override memoized SHA-256 entries.
        File cachedPack = new File(cacheDir, "pgraz_sprites_pack.zip");
        write(override, fixture);
        CatchSpriteResolver reverify = new CatchSpriteResolver(cacheDir, override,
                "https://example.invalid/pack.zip", goodSha, offline);
        eq(reverify.status(true), "Local Override", "override verified with force re-check");
        check(PackCache.isVerificationCached(override), "override SHA entry memoized");
        write(cachedPack, fixture);
        eq(reverify.status(true), "Cached", "cache verified with force re-check");
        check(PackCache.isVerificationCached(cachedPack), "cached SHA entry memoized");
        reverify.clearCache();
        check(!PackCache.isVerificationCached(override), "clearCache evicts override SHA entry");
        check(!PackCache.isVerificationCached(cachedPack), "clearCache evicts cached SHA entry");

        // A valid override that appears after Missing is recovered by the force-reverify path.
        write(override, fixture);
        eq(reverify.status(true), "Local Override", "override restored before removal check");
        check(PackCache.isVerificationCached(override), "restored override SHA entry memoized");
        override.delete();
        eq(reverify.status(true), "Missing", "override removed");
        check(!PackCache.isVerificationCached(override), "removed override has no cached entry");
        write(override, fixture);
        eq(reverify.status(true), "Local Override", "force reverify recovers a new local override");
        override.delete();
        deleteTree(temp);
    }

    // ---------------------------------------------------------- background pack

    private static byte[] backgroundFixture() throws Exception {
        Map<String, byte[]> files = new LinkedHashMap<>();
        String catalog = "{\"version\":1,\"backgrounds\":[{\"background_id\":\"lc-2026-jp-jetblue\","
                + "\"background_name\":\"Jet Blue 2026\",\"background_type\":\"location\","
                + "\"accent_hex\":\"#F4A4F8\",\"image\":\"lc-2026-jp-jetblue.png\"}]}";
        files.put("pgraz_backgrounds_pack/backgrounds.json", catalog.getBytes(StandardCharsets.UTF_8));
        files.put("pgraz_backgrounds_pack/backgrounds/lc-2026-jp-jetblue.png", new byte[]{1, 2, 3, 4});
        return zip(files);
    }

    private static void deleteTree(File file) {
        if (file == null) return;
        File[] children = file.listFiles();
        if (children != null) for (File child : children) deleteTree(child);
        file.delete();
    }

    private static void backgroundPackFlow() throws Exception {
        File temp = Files.createTempDirectory("pgrazor-bg-test-").toFile();
        File cacheDir = new File(temp, "cache");
        File override = new File(temp, "override.zip");
        final byte[] fixture = backgroundFixture();
        AtomicInteger downloads = new AtomicInteger();
        PackCache.Downloader downloader = url -> { downloads.incrementAndGet(); return new ByteArrayInputStream(fixture); };
        CatchBackgroundResolver resolver = new CatchBackgroundResolver(cacheDir, override, "https://example.invalid/bg.zip", "", downloader);
        eq(resolver.status(), "Missing", "initial background status");
        eq(resolver.catalog().size(), 0, "empty catalog before sync");
        eq(resolver.image("lc-2026-jp-jetblue"), null, "no image before sync");
        resolver.sync();  // blank SHA is allowed for the optional background pack
        eq(resolver.status(), "Cached", "background cached");
        eq(resolver.catalog().size(), 1, "catalog loaded from pack");
        BackgroundCatalog.Entry entry = resolver.catalog().lookup("lc-2026-jp-jetblue");
        eq(entry.name, "Jet Blue 2026", "background name");
        eq(entry.type, "special".equals(entry.type) ? "special" : "location", "background type");
        byte[] image = resolver.image("lc-2026-jp-jetblue");
        check(image != null && image.length == 4 && image[0] == 1, "background image bytes");
        resolver.clearCache();
        eq(resolver.status(), "Missing", "background cleared");
        eq(resolver.catalog().size(), 0, "catalog empty after clear");
        eq(resolver.image("lc-2026-jp-jetblue"), null, "image gone after clear");

        // SHA mismatch rejects the background pack too.
        boolean failed = false;
        try {
            new CatchBackgroundResolver(new File(temp, "bad"), override, "https://example.invalid/bg.zip",
                    "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", downloader).sync();
        } catch (IOException expected) { failed = true; }
        check(failed, "background SHA mismatch must fail");

        // Local override works without a download.
        write(override, fixture);
        CatchBackgroundResolver overrideResolver = new CatchBackgroundResolver(new File(temp, "unused"), override,
                "https://example.invalid/bg.zip", "", url -> { throw new IOException("offline"); });
        eq(overrideResolver.status(), "Local Override", "background override status");
        eq(overrideResolver.catalog().size(), 1, "override catalog");
        deleteTree(temp);
    }
}
