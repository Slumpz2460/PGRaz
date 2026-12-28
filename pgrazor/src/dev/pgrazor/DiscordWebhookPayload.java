package dev.pgrazor;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Locale;
import org.json.JSONObject;

/** Pure payload helpers for the Discord catch webhook (no Android imports, host-JVM testable). */
final class DiscordWebhookPayload {
    static final String USERNAME = "PGRazor";
    private static final String[] DISCORD_HOSTS = {"discord.com", "discordapp.com", "ptb.discord.com", "canary.discord.com"};

    private DiscordWebhookPayload() {}

    static boolean validWebhookUrl(String value) {
        if (value == null) return false;
        String url = value.trim();
        if (url.isEmpty() || url.length() > 500) return false;
        try {
            URL parsed = new URL(url);
            if (!"https".equalsIgnoreCase(parsed.getProtocol())) return false;
            String host = parsed.getHost() == null ? "" : parsed.getHost().toLowerCase(Locale.US);
            boolean known = false;
            for (String allowed : DISCORD_HOSTS) if (allowed.equals(host)) known = true;
            if (!known) return false;
            String path = parsed.getPath() == null ? "" : parsed.getPath();
            return path.startsWith("/api/webhooks/") && path.length() > "/api/webhooks/".length();
        } catch (IOException invalid) {
            return false;
        }
    }

    /** Masked form for display: never shows the full webhook token. */
    static String maskedUrl(String value) {
        if (value == null || value.trim().isEmpty()) return "";
        String url = value.trim();
        if (url.length() <= 42) return url.substring(0, Math.min(url.length(), 10)) + "…";
        return url.substring(0, 34) + "…" + url.substring(url.length() - 4);
    }

    static JSONObject defaultFilters() {
        JSONObject filters = new JSONObject();
        try {
            for (String badge : CatchEventNormalizer.BADGES) filters.put(badge, true);
            filters.put(CatchEventNormalizer.FILTER_ALL, false);
            filters.put(CatchEventNormalizer.FILTER_CARD_PNG, true);
        } catch (org.json.JSONException ignored) {}
        return filters;
    }

    static String describeEvent(JSONObject event) {
        if (event == null) return "Catch";
        StringBuilder line = new StringBuilder();
        List<String> badges = CatchEventNormalizer.badgeList(event);
        if (!badges.isEmpty()) line.append(join(badges, " ")).append(" · ");
        String species = event.optString("species_name", "").trim();
        int dex = event.optInt("dex", 0);
        if (species.isEmpty()) species = dex > 0 ? "#" + dex : "Pokémon";
        line.append(species);
        int cp = event.optInt("cp", 0);
        if (cp > 0) line.append(" · CP ").append(cp);
        String costume = CatchEventNormalizer.cleanName(event.opt("costume_name"));
        if (costume != null && !"null".equals(costume)) line.append(" · ").append(costume);
        String background = CatchEventNormalizer.cleanName(event.opt("background_name"));
        if (background != null && !"null".equals(background)) line.append(" · ").append(background);
        return line.toString();
    }

    private static String join(List<String> values, String separator) {
        StringBuilder out = new StringBuilder();
        for (String value : values) {
            if (out.length() > 0) out.append(separator);
            out.append(value);
        }
        return out.toString();
    }

    static final String TEST_CARD_FILENAME = "test_card.png";
    static final String TEST_CARD_ATTACHMENT = "attachment://test_card.png";

    static String testPayloadJson() {
        return testPayloadJson(true);
    }

    /** Test message payload: the test card embed (attachment://test_card.png) plus a short caption. */
    static String testPayloadJson(boolean withCard) {
        try {
            JSONObject payload = new JSONObject();
            payload.put("username", USERNAME);
            payload.put("content", "PGRazor webhook test");
            JSONObject mentions = new JSONObject();
            mentions.put("parse", new org.json.JSONArray());
            payload.put("allowed_mentions", mentions);
            if (withCard) {
                JSONObject image = new JSONObject();
                image.put("url", TEST_CARD_ATTACHMENT);
                JSONObject embed = new JSONObject();
                embed.put("title", "PGRazor webhook test");
                embed.put("image", image);
                org.json.JSONArray embeds = new org.json.JSONArray();
                embeds.put(embed);
                payload.put("embeds", embeds);
            }
            return payload.toString();
        } catch (org.json.JSONException malformed) {
            return withCard
                    ? "{\"username\":\"PGRazor\",\"embeds\":[{\"image\":{\"url\":\"attachment://test_card.png\"}}]}"
                    : "{\"username\":\"PGRazor\",\"content\":\"PGRazor webhook test\"}";
        }
    }

    /** Minimal 16x16 solid PNG used when no rendered test card is available. */
    static byte[] testCardFallbackPng() {
        return new byte[]{
                -119, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82,
                0, 0, 0, 16, 0, 0, 0, 16, 8, 6, 0, 0, 0, 31, -13, -1, 97,
                0, 0, 0, 25, 73, 68, 65, 84, 120, -38, 99, 80, -88, 122, -16, -97,
                18, -52, 48, 106, -64, -88, 1, -93, 6, 12, 23, 3, 0, -107, -52,
                121, 31, -88, 60, -25, 54, 0, 0, 0, 0, 73, 69, 78, 68, -82, 66,
                96, -126};
    }

    static String catchPayloadJson(JSONObject event, String content, boolean withCard) {
        try {
            JSONObject payload = new JSONObject();
            payload.put("username", USERNAME);
            payload.put("content", content == null ? "Catch" : content);
            JSONObject mentions = new JSONObject();
            mentions.put("parse", new org.json.JSONArray());
            payload.put("allowed_mentions", mentions);
            if (withCard) {
                JSONObject image = new JSONObject();
                image.put("url", "attachment://catch.png");
                JSONObject embed = new JSONObject();
                embed.put("image", image);
                org.json.JSONArray embeds = new org.json.JSONArray();
                embeds.put(embed);
                payload.put("embeds", embeds);
            }
            return payload.toString();
        } catch (org.json.JSONException malformed) {
            return "{\"content\":\"Catch\"}";
        }
    }

    /** multipart/form-data body with payload_json and files[0] PNG. */
    static byte[] multipart(String boundary, String payloadJson, String filename, byte[] png) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        String safeName = filename == null || filename.isEmpty() ? "catch.png" : filename.replace("\"", "");
        write(out, "--" + boundary + "\r\n");
        write(out, "Content-Disposition: form-data; name=\"payload_json\"\r\n");
        write(out, "Content-Type: application/json; charset=utf-8\r\n\r\n");
        write(out, payloadJson == null ? "{}" : payloadJson);
        write(out, "\r\n");
        if (png != null && png.length > 0) {
            write(out, "--" + boundary + "\r\n");
            write(out, "Content-Disposition: form-data; name=\"files[0]\"; filename=\"" + safeName + "\"\r\n");
            write(out, "Content-Type: image/png\r\n\r\n");
            out.write(png);
            write(out, "\r\n");
        }
        write(out, "--" + boundary + "--\r\n");
        return out.toByteArray();
    }

    private static void write(ByteArrayOutputStream out, String text) throws IOException {
        out.write(text.getBytes(StandardCharsets.UTF_8));
    }
}
