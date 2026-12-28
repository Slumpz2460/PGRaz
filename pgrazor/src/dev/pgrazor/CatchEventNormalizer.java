package dev.pgrazor;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Iterator;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Normalizes native catch records into webhook events.  Adds costume_id/costume_name and
 * background_id/background_name/background_type, computes the deduplicated badge list (SHUNDO
 * replaces HUNDO + SHINY) and suppresses COSTUME/BG pills for empty or zero values.
 */
public final class CatchEventNormalizer {
    public static final String BADGE_SHUNDO = "SHUNDO", BADGE_HUNDO = "HUNDO", BADGE_SHINY = "SHINY",
            BADGE_COSTUME = "COSTUME", BADGE_BG = "BG";
    public static final String FILTER_ALL = "All Catches", FILTER_CARD_PNG = "Card PNG";
    public static final String[] BADGES = {BADGE_SHUNDO, BADGE_HUNDO, BADGE_SHINY, BADGE_COSTUME, BADGE_BG};
    public static final String[] FILTERS = {BADGE_SHUNDO, BADGE_HUNDO, BADGE_SHINY, BADGE_COSTUME,
            BADGE_BG, FILTER_ALL, FILTER_CARD_PNG};
    private static final Pattern DIGITS = Pattern.compile("^[0-9]+$");

    private CatchEventNormalizer() {}

    static String cleanToken(Object value) {
        if (value == null || value == JSONObject.NULL) return null;
        String text = String.valueOf(value).trim();
        if (text.isEmpty()) return null;
        String lower = text.toLowerCase(Locale.US);
        if ("none".equals(lower) || "null".equals(lower) || "0".equals(lower) || "-1".equals(lower)) return null;
        return text;
    }

    static int parseId(Object value) {
        if (value == null || value == JSONObject.NULL || value instanceof Boolean) return 0;
        if (value instanceof Number) {
            int number = ((Number) value).intValue();
            return number > 0 ? number : 0;
        }
        String text = String.valueOf(value).trim();
        if (!DIGITS.matcher(text).matches()) return 0;
        try {
            int number = Integer.parseInt(text);
            return number > 0 ? number : 0;
        } catch (NumberFormatException overflow) {
            return 0;
        }
    }

    static String cleanName(Object value) {
        if (value == null || value == JSONObject.NULL) return null;
        String text = String.valueOf(value).trim();
        if (text.isEmpty()) return null;
        String lower = text.toLowerCase(Locale.US);
        if ("none".equals(lower) || "null".equals(lower) || "0".equals(lower) || "-1".equals(lower)) return null;
        return text;
    }

    private static boolean allFifteen(JSONArray iv) {
        if (iv == null || iv.length() < 3) return false;
        for (int i = 0; i < 3; i++) if (iv.optInt(i, -1) != 15) return false;
        return true;
    }

    public static boolean isHundo(JSONObject event) {
        if (event == null) return false;
        if (event.optBoolean("hundo", false)) return true;
        if (allFifteen(event.optJSONArray("iv"))) return true;
        if (event.has("iv_percent") && !event.isNull("iv_percent")) {
            try {
                if (Math.abs(Double.parseDouble(String.valueOf(event.opt("iv_percent"))) - 100.0) < 1e-9) return true;
            } catch (NumberFormatException ignored) {}
        }
        if (event.has("atk_iv") && event.optInt("atk_iv", -1) == 15
                && event.optInt("def_iv", -1) == 15 && event.optInt("sta_iv", -1) == 15) return true;
        return false;
    }

    private static boolean hasCostume(JSONObject normalized) {
        return parseId(normalized.opt("costume_id")) > 0 || cleanName(normalized.opt("costume_name")) != null;
    }

    private static boolean hasBackground(JSONObject normalized) {
        return cleanToken(normalized.opt("background_id")) != null || cleanToken(normalized.opt("background_name")) != null;
    }

    /** Badge labels in stable order, with SHUNDO never repeated as HUNDO or SHINY. */
    public static List<String> badges(JSONObject normalized) {
        List<String> result = new ArrayList<>();
        if (normalized == null) return result;
        boolean shiny = normalized.optBoolean("shiny", false);
        boolean hundo = isHundo(normalized);
        if (shiny && hundo) {
            result.add(BADGE_SHUNDO);
        } else {
            if (hundo) result.add(BADGE_HUNDO);
            if (shiny) result.add(BADGE_SHINY);
        }
        if (hasCostume(normalized)) result.add(BADGE_COSTUME);
        if (hasBackground(normalized)) result.add(BADGE_BG);
        return result;
    }

    public static JSONObject normalize(JSONObject raw, BackgroundCatalog catalog, JSONObject costumeNames) {
        JSONObject out = new JSONObject();
        if (raw != null) {
            try {
                Iterator<String> keys = raw.keys();
                while (keys.hasNext()) {
                    String key = keys.next();
                    out.put(key, raw.opt(key));
                }
            } catch (org.json.JSONException ignored) {}
        }
        try {
            // Costume: positive numeric id and a readable name; 0 / "none" / null become null fields.
            int costumeId = parseId(raw == null ? null : raw.opt("costume_id"));
            if (costumeId == 0) costumeId = parseId(raw == null ? null : raw.opt("costume"));
            String costumeName = cleanName(raw == null ? null : raw.opt("costume_name"));
            if (costumeId > 0) {
                if (costumeName == null && costumeNames != null) costumeName = cleanName(costumeNames.opt(String.valueOf(costumeId)));
                if (costumeName == null) costumeName = "Costume " + costumeId;
            } else if (costumeName == null && raw != null && raw.opt("costume") instanceof String) {
                String token = cleanToken(raw.opt("costume"));
                if (token != null && !DIGITS.matcher(token).matches()) costumeName = token;
            }
            out.put("costume", costumeId > 0 ? (Object) costumeId : (costumeName == null ? 0 : (Object) costumeName));
            out.put("costume_id", costumeId > 0 ? (Object) costumeId : JSONObject.NULL);
            out.put("costume_name", costumeName == null ? JSONObject.NULL : costumeName);

            // Background: normalized id, catalog name and type (location | special).
            String backgroundId = cleanToken(raw == null ? null : raw.opt("background_id"));
            if (backgroundId == null) backgroundId = cleanToken(raw == null ? null : raw.opt("background"));
            String backgroundName = cleanName(raw == null ? null : raw.opt("background_name"));
            BackgroundCatalog.Entry entry = backgroundId == null || catalog == null ? null : catalog.lookup(backgroundId);
            if (entry != null) {
                backgroundId = entry.id;
                if (backgroundName == null) backgroundName = entry.name;
            }
            String backgroundType = null;
            if (backgroundId != null) {
                backgroundType = entry != null ? entry.type : BackgroundCatalog.inferType(backgroundId);
                if (backgroundName == null) backgroundName = backgroundId;
            }
            out.put("background", backgroundId == null ? JSONObject.NULL : backgroundId);
            out.put("background_id", backgroundId == null ? JSONObject.NULL : backgroundId);
            out.put("background_name", backgroundName == null ? JSONObject.NULL : backgroundName);
            out.put("background_type", backgroundType == null ? JSONObject.NULL : backgroundType);
            if (entry != null) {
                if (!entry.accentHex.isEmpty()) out.put("background_accent_hex", entry.accentHex);
                if (!entry.image.isEmpty()) out.put("background_image", entry.image);
            } else {
                out.remove("background_accent_hex");
                out.remove("background_image");
            }
            out.put("badges", new JSONArray(badges(out)));
        } catch (org.json.JSONException malformed) {
            return out;
        }
        return out;
    }

    public static JSONObject normalize(JSONObject raw) {
        return normalize(raw, BackgroundCatalog.empty(), null);
    }

    /** Event filter check.  "All Catches" passes everything; otherwise any active badge matches. */
    public static boolean passesFilters(JSONObject normalized, JSONObject filters) {
        if (filters == null) return true;
        if (filters.optBoolean(FILTER_ALL, false)) return true;
        for (String badge : badges(normalized)) {
            if (filters.optBoolean(badge, false)) return true;
        }
        return false;
    }

    public static List<String> badgeList(JSONObject normalized) {
        JSONArray array = normalized == null ? null : normalized.optJSONArray("badges");
        if (array == null) return badges(normalized);
        List<String> result = new ArrayList<>();
        for (int i = 0; i < array.length(); i++) {
            String value = array.optString(i, "");
            if (!value.isEmpty()) result.add(value);
        }
        return Collections.unmodifiableList(result);
    }
}
