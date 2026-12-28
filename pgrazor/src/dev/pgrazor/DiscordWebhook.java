package dev.pgrazor;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Iterator;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;
import org.json.JSONObject;

/**
 * Discord catch webhook settings, pack sync actions, test message and catch dispatch.
 * Settings live in an app-private preferences file; the webhook URL is never put into
 * backups or logs, and the dialog field is masked.
 */
final class DiscordWebhook {
    interface Callback { void done(boolean ok, String message); }

    static final String PREFS = "pgrazor-webhooks-v1";
    static final String KEY_ENABLED = "enabled", KEY_URL = "url";
    static final String KEY_SPRITE_URL = "sprite_url", KEY_SPRITE_SHA = "sprite_sha256";
    static final String KEY_BACKGROUND_URL = "background_url", KEY_BACKGROUND_SHA = "background_sha256";
    static final String BACKGROUND_DEFAULT_URL = CatchBackgroundResolver.DEFAULT_RELEASE_URL;
    static final Executor EXECUTOR = Executors.newSingleThreadExecutor(runnable -> {
        Thread thread = new Thread(runnable, "pgrazor-webhook");
        thread.setDaemon(true);
        return thread;
    });

    private DiscordWebhook() {}

    private static SharedPreferences prefs() {
        Context app = Control.application();
        return app == null ? null : app.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static boolean enabled() {
        SharedPreferences p = prefs();
        return p != null && p.getBoolean(KEY_ENABLED, false);
    }

    static void setEnabled(boolean value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putBoolean(KEY_ENABLED, value).apply();
    }

    static String webhookUrl() {
        SharedPreferences p = prefs();
        return p == null ? "" : p.getString(KEY_URL, "");
    }

    static void setWebhookUrl(String value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putString(KEY_URL, value == null ? "" : value.trim()).apply();
    }

    static String filterKey(String name) { return "filter:" + name; }

    static JSONObject filters() {
        JSONObject defaults = DiscordWebhookPayload.defaultFilters();
        SharedPreferences p = prefs();
        if (p == null) return defaults;
        JSONObject out = new JSONObject();
        try {
            Iterator<String> keys = defaults.keys();
            while (keys.hasNext()) {
                String name = keys.next();
                out.put(name, p.getBoolean(filterKey(name), defaults.optBoolean(name, false)));
            }
        } catch (org.json.JSONException ignored) {}
        return out;
    }

    static boolean filter(String name) { return filters().optBoolean(name, false); }

    static void setFilter(String name, boolean value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putBoolean(filterKey(name), value).apply();
    }

    // ------------------------------------------------------------------ pack settings

    static String spritePackUrl() {
        SharedPreferences p = prefs();
        String value = p == null ? null : p.getString(KEY_SPRITE_URL, null);
        return value == null ? CatchSpriteResolver.DEFAULT_RELEASE_URL : value;
    }

    static void setSpritePackUrl(String value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putString(KEY_SPRITE_URL, value == null ? "" : value.trim()).apply();
    }

    static String spritePackSha256() {
        SharedPreferences p = prefs();
        String value = p == null ? null : p.getString(KEY_SPRITE_SHA, null);
        return value == null ? CatchSpriteResolver.DEFAULT_SHA256 : value;
    }

    static void setSpritePackSha256(String value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putString(KEY_SPRITE_SHA, value == null ? "" : value.trim()).apply();
    }

    static String backgroundPackUrl() {
        SharedPreferences p = prefs();
        String value = p == null ? null : p.getString(KEY_BACKGROUND_URL, null);
        return value == null ? BACKGROUND_DEFAULT_URL : value;
    }

    static void setBackgroundPackUrl(String value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putString(KEY_BACKGROUND_URL, value == null ? "" : value.trim()).apply();
    }

    static String backgroundPackSha256() {
        SharedPreferences p = prefs();
        String value = p == null ? null : p.getString(KEY_BACKGROUND_SHA, null);
        return value == null ? CatchBackgroundResolver.DEFAULT_SHA256 : value;
    }

    static void setBackgroundPackSha256(String value) {
        SharedPreferences p = prefs();
        if (p != null) p.edit().putString(KEY_BACKGROUND_SHA, value == null ? "" : value.trim()).apply();
    }

    // ---------------------------------------------------------------------- resolvers

    static File filesDir() {
        Context app = Control.application();
        return app == null ? new File(".") : app.getFilesDir();
    }

    static CatchSpriteResolver spriteResolver() {
        return new CatchSpriteResolver(new File(filesDir(), "sprites"), CatchSpriteResolver.DEFAULT_LOCAL_OVERRIDE,
                spritePackUrl(), spritePackSha256(), PackCache.HTTP);
    }

    static CatchBackgroundResolver backgroundResolver() {
        return new CatchBackgroundResolver(new File(filesDir(), "backgrounds"), CatchBackgroundResolver.DEFAULT_LOCAL_OVERRIDE,
                backgroundPackUrl(), backgroundPackSha256(), PackCache.HTTP);
    }

    static String spriteStatus() { return spriteStatus(false); }
    static String spriteStatus(boolean forceReverify) {
        CatchSpriteResolver resolver = spriteResolver();
        if (forceReverify) resolver.forgetVerification();
        return resolver.status();
    }
    static String backgroundStatus() { return backgroundStatus(false); }
    static String backgroundStatus(boolean forceReverify) {
        CatchBackgroundResolver resolver = backgroundResolver();
        if (forceReverify) resolver.forgetVerification();
        return resolver.status();
    }
    static void syncSprites() throws IOException { spriteResolver().sync(); }
    static void clearSpriteCache() { spriteResolver().clearCache(); }
    static void syncBackgrounds() throws IOException { backgroundResolver().sync(); }
    static void clearBackgroundCache() { backgroundResolver().clearCache(); }

    // ------------------------------------------------------------------------- HTTP

    private static HttpURLConnection open(String webhookUrl, String method) throws IOException {
        if (!DiscordWebhookPayload.validWebhookUrl(webhookUrl)) throw new IOException("Enter a valid Discord webhook URL");
        HttpURLConnection connection = (HttpURLConnection) new URL(webhookUrl.trim()).openConnection();
        connection.setRequestMethod(method);
        connection.setConnectTimeout(15000);
        connection.setReadTimeout(30000);
        connection.setDoOutput(true);
        connection.setRequestProperty("User-Agent", "PGRazor-webhook/1.0");
        return connection;
    }

    private static int finish(HttpURLConnection connection) throws IOException {
        int status = connection.getResponseCode();
        InputStream in = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
        if (in != null) {
            try {
                byte[] buffer = new byte[4096];
                while (in.read(buffer) > 0) { /* drain */ }
            } finally {
                in.close();
            }
        }
        return status;
    }

    static int postJson(String webhookUrl, String json) throws IOException {
        HttpURLConnection connection = open(webhookUrl, "POST");
        try {
            byte[] body = json.getBytes(StandardCharsets.UTF_8);
            connection.setRequestProperty("Content-Type", "application/json; charset=utf-8");
            connection.setFixedLengthStreamingMode(body.length);
            OutputStream out = connection.getOutputStream();
            try { out.write(body); } finally { out.close(); }
            return finish(connection);
        } finally {
            connection.disconnect();
        }
    }

    static int postMultipart(String webhookUrl, String payloadJson, String filename, byte[] png) throws IOException {
        HttpURLConnection connection = open(webhookUrl, "POST");
        try {
            String boundary = "----PGRazorBoundary" + System.nanoTime();
            byte[] body = DiscordWebhookPayload.multipart(boundary, payloadJson, filename, png);
            connection.setRequestProperty("Content-Type", "multipart/form-data; boundary=" + boundary);
            connection.setFixedLengthStreamingMode(body.length);
            OutputStream out = connection.getOutputStream();
            try { out.write(body); } finally { out.close(); }
            return finish(connection);
        } finally {
            connection.disconnect();
        }
    }

    // -------------------------------------------------------------------- actions

    static void sendTest(Executor executor, final Callback callback) {
        final String url = webhookUrl();
        (executor == null ? EXECUTOR : executor).execute(() -> {
            boolean ok = false;
            String message;
            try {
                if (!DiscordWebhookPayload.validWebhookUrl(url)) throw new IOException("Enter a valid Discord webhook URL first");
                byte[] png = null;
                try {
                    Bitmap card = CatchWebhookCardRenderer.renderTestCard();
                    if (card != null) {
                        ByteArrayOutputStream out = new ByteArrayOutputStream();
                        card.compress(Bitmap.CompressFormat.PNG, 100, out);
                        png = out.toByteArray();
                        card.recycle();
                    }
                } catch (Throwable unavailable) {
                    png = null;
                }
                if (png == null || png.length == 0) png = DiscordWebhookPayload.testCardFallbackPng();
                int status = postMultipart(url, DiscordWebhookPayload.testPayloadJson(),
                        DiscordWebhookPayload.TEST_CARD_FILENAME, png);
                ok = status >= 200 && status < 300;
                message = ok ? "Test card sent (HTTP " + status + ")" : "Discord returned HTTP " + status;
            } catch (Exception error) {
                message = error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage();
            }
            if (callback != null) callback.done(ok, message);
        });
    }

    /** Normalizes a native catch-record JSON, applies the filters and posts it asynchronously. */
    static void onCatchRecord(String json) {
        if (!enabled() || json == null) return;
        final String url = webhookUrl();
        if (!DiscordWebhookPayload.validWebhookUrl(url)) return;
        final JSONObject raw;
        try {
            raw = new JSONObject(json);
        } catch (Exception malformed) {
            return;
        }
        final CatchBackgroundResolver backgrounds = backgroundResolver();
        final JSONObject normalized = CatchEventNormalizer.normalize(raw, backgrounds.catalog(), null);
        if (!CatchEventNormalizer.passesFilters(normalized, filters())) return;
        final CatchSpriteResolver sprites = spriteResolver();
        final boolean withCard = filter(CatchEventNormalizer.FILTER_CARD_PNG);
        EXECUTOR.execute(() -> {
            try {
                byte[] png = null;
                if (withCard) {
                    Bitmap card = CatchWebhookCardRenderer.renderEvent(normalized, sprites, backgrounds);
                    if (card != null) {
                        ByteArrayOutputStream out = new ByteArrayOutputStream();
                        card.compress(Bitmap.CompressFormat.PNG, 100, out);
                        png = out.toByteArray();
                        card.recycle();
                    }
                }
                String content = DiscordWebhookPayload.describeEvent(normalized);
                String payload = DiscordWebhookPayload.catchPayloadJson(normalized, content, png != null);
                if (png != null) postMultipart(url, payload, "catch.png", png);
                else postJson(url, payload);
            } catch (Exception error) {
                Control.event("discord-webhook", "send failed: " + error.getMessage());
            }
        });
    }
}
