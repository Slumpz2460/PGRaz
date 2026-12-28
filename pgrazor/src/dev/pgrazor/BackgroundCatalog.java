package dev.pgrazor;

import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Lightweight background catalog compatible with dittobase.com/pokemon-go/backgrounds identifiers.
 * Schema: {"version":1,"backgrounds":[{"background_id","background_name","background_type",
 * "accent_hex","image"}]}.  background_type is "location" or "special".
 */
public final class BackgroundCatalog {
    public static final String TYPE_LOCATION = "location";
    public static final String TYPE_SPECIAL = "special";
    public static final String DITTOBASE_URL = "https://www.dittobase.com/pokemon-go/backgrounds";
    private static final Pattern HEX = Pattern.compile("^#?([0-9a-fA-F]{6})$");

    public static final class Entry {
        public final String id, name, type, accentHex, image;

        public Entry(String id, String name, String type, String accentHex, String image) {
            this.id = id;
            this.name = name;
            this.type = type;
            this.accentHex = accentHex == null ? "" : accentHex;
            this.image = image == null ? "" : image;
        }
    }

    private final Map<String, Entry> entries = new LinkedHashMap<>();

    private BackgroundCatalog() {}

    public static BackgroundCatalog empty() { return new BackgroundCatalog(); }

    public static String normalizeId(String value) {
        if (value == null) return "";
        String id = value.trim().toLowerCase(Locale.US);
        while (id.startsWith("backgrounds/")) id = id.substring("backgrounds/".length());
        for (String extension : new String[]{".jpeg", ".jpg", ".png", ".webp"}) {
            if (id.endsWith(extension)) { id = id.substring(0, id.length() - extension.length()); break; }
        }
        return id;
    }

    public static String inferType(String id) {
        String value = normalizeId(id);
        if (value.startsWith("sb-") || value.contains("special") || value.contains("championship")
                || value.contains("worlds")) return TYPE_SPECIAL;
        return TYPE_LOCATION;
    }

    public static String normalizeType(String type, String id) {
        String value = type == null ? "" : type.trim().toLowerCase(Locale.US);
        if (TYPE_LOCATION.equals(value) || TYPE_SPECIAL.equals(value)) return value;
        return inferType(id);
    }

    static String normalizeHex(String value) {
        if (value == null) return "";
        Matcher matcher = HEX.matcher(value.trim());
        return matcher.matches() ? "#" + matcher.group(1).toLowerCase(Locale.US) : "";
    }

    private static String titleOf(String id) {
        String[] parts = id.split("[-_\\s]+");
        StringBuilder out = new StringBuilder();
        for (String part : parts) {
            if (part.isEmpty()) continue;
            if (out.length() > 0) out.append(' ');
            out.append(Character.toUpperCase(part.charAt(0)));
            if (part.length() > 1) out.append(part.substring(1));
        }
        return out.length() == 0 ? id : out.toString();
    }

    public static BackgroundCatalog parse(String json) {
        BackgroundCatalog catalog = new BackgroundCatalog();
        if (json == null || json.trim().isEmpty()) return catalog;
        try {
            JSONObject root = new JSONObject(json);
            JSONArray array = root.optJSONArray("backgrounds");
            if (array == null) array = root.optJSONArray("items");
            if (array == null) return catalog;
            for (int i = 0; i < array.length(); i++) {
                JSONObject item = array.optJSONObject(i);
                if (item == null) continue;
                String id = normalizeId(item.optString("background_id", item.optString("id", "")));
                if (id.isEmpty()) continue;
                String name = item.optString("background_name", item.optString("name", ""));
                if (name.trim().isEmpty()) name = titleOf(id);
                String type = normalizeType(item.optString("background_type", item.optString("type", "")), id);
                String accent = normalizeHex(item.optString("accent_hex", item.optString("accent", "")));
                String image = item.optString("image", "");
                catalog.entries.put(id, new Entry(id, name.trim(), type, accent, image));
            }
        } catch (org.json.JSONException malformed) {
            return catalog;
        }
        return catalog;
    }

    public BackgroundCatalog add(String id, String name, String type, String accentHex, String image) {
        String key = normalizeId(id);
        if (key.isEmpty()) return this;
        String cleanName = name == null || name.trim().isEmpty() ? titleOf(key) : name.trim();
        String cleanType = normalizeType(type, key);
        entries.put(key, new Entry(key, cleanName, cleanType, normalizeHex(accentHex), image));
        return this;
    }

    public Entry lookup(String id) {
        String key = normalizeId(id);
        if (key.isEmpty()) return null;
        Entry direct = entries.get(key);
        if (direct != null) return direct;
        for (Entry entry : entries.values()) {
            if (entry.name != null && entry.name.equalsIgnoreCase(id == null ? "" : id.trim())) return entry;
        }
        return null;
    }

    public int size() { return entries.size(); }

    public String toJson() {
        try {
            JSONObject root = new JSONObject();
            root.put("version", 1);
            root.put("source", DITTOBASE_URL);
            JSONArray array = new JSONArray();
            for (Entry entry : entries.values()) {
                JSONObject item = new JSONObject();
                item.put("background_id", entry.id);
                item.put("background_name", entry.name);
                item.put("background_type", entry.type);
                item.put("accent_hex", entry.accentHex);
                if (!entry.image.isEmpty()) item.put("image", entry.image);
                array.put(item);
            }
            root.put("backgrounds", array);
            return root.toString();
        } catch (org.json.JSONException malformed) {
            return "{\"version\":1,\"backgrounds\":[]}";
        }
    }
}
