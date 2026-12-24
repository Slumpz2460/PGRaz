package dev.pgrazor;

import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * In-game text catalog for the PGRazor Android UI.
 *
 * <p>Pure Java with no Android imports, so the locale tables and tag resolution run under the host
 * JVM test suite. Supported UI locales: English (default and fallback), Spanish, French, Arabic,
 * Brazilian Portuguese, Russian, Simplified Chinese, Japanese, German, Korean, Italian, Turkish,
 * Indonesian, Dutch, Swedish, Norwegian Bokmål, Danish, Greek, Thai, Vietnamese, Persian, Polish,
 * Ukrainian, Hebrew and Malay. The saved setting is {@code ui_language} (default {@code auto});
 * {@code auto} resolves from the device locale on first use and resolves to one of the supported
 * concrete tags. Each locale table lives in its own {@code I18nData*} class and is loaded on demand
 * to keep the class initializer and method bytecode below the JVM and DEX limits.
 */
public final class I18n {
    public static final String SETTING_KEY = "ui_language";
    public static final String AUTO = "auto";
    public static final String EN_TAG = "en";
    public static final String PT_BR_TAG = "pt-BR";
    public static final String RU_TAG = "ru";
    public static final String ZH_TAG = "zh";

    /** Concrete locale tags with a full table (English fallback is included). */
    public static final String[] SUPPORTED = {
        "en", "es", "fr", "ar", "pt-BR", "ru", "zh", "ja", "de", "ko", "it", "tr",
        "id", "nl", "sv", "nb", "da", "el", "th", "vi", "fa", "pl", "uk", "he", "ms"
    };

    /** Values accepted for the saved {@code ui_language} setting, including {@code auto}. */
    public static final String[] UI_LANGUAGE_VALUES = {
        "auto", "en", "es", "fr", "ar", "pt-BR", "ru", "zh", "ja", "de", "ko", "it", "tr",
        "id", "nl", "sv", "nb", "da", "el", "th", "vi", "fa", "pl", "uk", "he", "ms"
    };

    private I18n() {}

    private static final Map<String, String> EN = I18nDataEn.table();

    private static final Map<String, Map<String, String>> TABLES = new HashMap<>();
    private static final Map<String, String> REVERSE = new HashMap<>();

    static {
        TABLES.put(EN_TAG, EN);
        // Every EN value maps back to its key so search can recognise an English label.
        for (Map.Entry<String, String> entry : EN.entrySet()) REVERSE.put(entry.getValue(), entry.getKey());
    }

    static Map<String, String> table(String[]... chunks) {
        Map<String, String> values = new LinkedHashMap<>();
        for (String[] rows : chunks) for (int i = 0; i + 1 < rows.length; i += 2) values.put(rows[i], rows[i + 1]);
        return values;
    }

    /** Returns the table for a canonical locale tag, loading its data class on first use. */
    static Map<String, String> tableFor(String tag) {
        if (tag == null) return null;
        Map<String, String> cached = TABLES.get(tag);
        if (cached != null) return cached;
        Map<String, String> loaded;
        switch (tag) {
            case "es": loaded = I18nDataEs.table(); break;
            case "fr": loaded = I18nDataFr.table(); break;
            case "ar": loaded = I18nDataAr.table(); break;
            case "pt-BR": loaded = I18nDataPtBr.table(); break;
            case "ru": loaded = I18nDataRu.table(); break;
            case "zh": loaded = I18nDataZh.table(); break;
            case "ja": loaded = I18nDataJa.table(); break;
            case "de": loaded = I18nDataDe.table(); break;
            case "ko": loaded = I18nDataKo.table(); break;
            case "it": loaded = I18nDataIt.table(); break;
            case "tr": loaded = I18nDataTr.table(); break;
            case "id": loaded = I18nDataId.table(); break;
            case "nl": loaded = I18nDataNl.table(); break;
            case "sv": loaded = I18nDataSv.table(); break;
            case "nb": loaded = I18nDataNb.table(); break;
            case "da": loaded = I18nDataDa.table(); break;
            case "el": loaded = I18nDataEl.table(); break;
            case "th": loaded = I18nDataTh.table(); break;
            case "vi": loaded = I18nDataVi.table(); break;
            case "fa": loaded = I18nDataFa.table(); break;
            case "pl": loaded = I18nDataPl.table(); break;
            case "uk": loaded = I18nDataUk.table(); break;
            case "he": loaded = I18nDataHe.table(); break;
            case "ms": loaded = I18nDataMs.table(); break;
            default: return null;
        }
        synchronized (TABLES) {
            Map<String, String> raced = TABLES.get(tag);
            if (raced != null) return raced;
            TABLES.put(tag, loaded);
        }
        return loaded;
    }

    /** Maps a lowercase ISO language code (including legacy Android codes) to its canonical tag, or null. */
    private static String canonicalLanguage(String language) {
        switch (language) {
            case "en": return EN_TAG;
            case "es": return "es";
            case "fr": return "fr";
            case "ar": return "ar";
            case "pt": return PT_BR_TAG;
            case "ru": return RU_TAG;
            case "zh": return ZH_TAG;
            case "ja": return "ja";
            case "de": return "de";
            case "ko": return "ko";
            case "it": return "it";
            case "tr": return "tr";
            case "in":
            case "id": return "id";
            case "nl": return "nl";
            case "sv": return "sv";
            case "nb":
            case "no":
            case "nn": return "nb";
            case "da": return "da";
            case "el": return "el";
            case "th": return "th";
            case "vi": return "vi";
            case "fa": return "fa";
            case "pl": return "pl";
            case "uk": return "uk";
            case "he":
            case "iw": return "he";
            case "ms": return "ms";
            default: return null;
        }
    }

    /**
     * Canonical saved setting for a raw tag. {@code auto}, null and blank stay {@code auto};
     * {@code pt}/{@code pt-*} become {@code pt-BR}; {@code zh}/{@code zh-*} become {@code zh};
     * {@code in} becomes {@code id}; {@code iw} becomes {@code he}; {@code no}/{@code nn} become
     * {@code nb}; any supported language prefix maps to its table; anything unknown falls to {@code en}.
     */
    public static String normalizeTag(String raw) {
        if (raw == null) return AUTO;
        String trimmed = raw.trim().replace('_', '-');
        if (trimmed.isEmpty()) return AUTO;
        String lower = trimmed.toLowerCase(Locale.ROOT);
        if (lower.equals(AUTO)) return AUTO;
        int dash = lower.indexOf('-');
        String base = dash < 0 ? lower : lower.substring(0, dash);
        String canonical = canonicalLanguage(base);
        return canonical == null ? EN_TAG : canonical;
    }

    /** First-use device locale detection. Unsupported device languages resolve to English. */
    public static String detectInitialLocale(Locale deviceLocale) {
        if (deviceLocale == null) return EN_TAG;
        String language = deviceLocale.getLanguage();
        if (language == null || language.isEmpty()) return EN_TAG;
        String canonical = canonicalLanguage(language.toLowerCase(Locale.ROOT));
        return canonical == null ? EN_TAG : canonical;
    }

    /** Concrete active locale for a saved setting and the device locale. */
    public static String resolveActiveLocale(String persistedSetting, Locale deviceLocale) {
        String normalized = normalizeTag(persistedSetting);
        if (normalized.equals(AUTO)) return detectInitialLocale(deviceLocale);
        return normalized;
    }

    /** Java locale used for String.format so numbers, distances and timers follow the active locale. */
    public static Locale localeFor(String activeTag) {
        String tag = normalizeTag(activeTag);
        if (tag.equals(EN_TAG)) return Locale.ENGLISH;
        if (tag.equals(PT_BR_TAG)) return new Locale("pt", "BR");
        if (tag.equals(ZH_TAG)) return Locale.SIMPLIFIED_CHINESE;
        return Locale.forLanguageTag(tag);
    }

    /** True for right-to-left locales: Arabic, Persian (Farsi) and Hebrew. */
    public static boolean isRtl(String tag) {
        String normalized = normalizeTag(tag);
        return normalized.equals("ar") || normalized.equals("fa") || normalized.equals("he");
    }

    /** Look up a key in the active locale, falling back to English, then to the key itself. */
    public static String t(String persistedSetting, Locale deviceLocale, String key) {
        if (key == null) return "";
        String active = resolveActiveLocale(persistedSetting, deviceLocale);
        Map<String, String> table = tableFor(active);
        String value = table == null ? null : table.get(key);
        if (value == null) value = EN.get(key);
        return value == null ? key : value;
    }

    /** Format a localized string with the resolved active locale. */
    public static String format(String persistedSetting, Locale deviceLocale, String key, Object... args) {
        String active = resolveActiveLocale(persistedSetting, deviceLocale);
        return String.format(localeFor(active), t(persistedSetting, deviceLocale, key), args);
    }

    /** Convenience: the current UI setting, supplied by Control when the Android app is running. */
    public static String activeTag() {
        return resolveActiveLocale(persistedSetting(), Locale.getDefault());
    }
    public static String t(String key) {
        return t(persistedSetting(), Locale.getDefault(), key);
    }
    public static String format(String key, Object... args) {
        return format(persistedSetting(), Locale.getDefault(), key, args);
    }

    /**
     * English fallback text for a label currently shown in any locale, so settings search can
     * still match the English synonyms (for example "fake gps", "gpx", "vgp", "joystick").
     */
    public static String englishEquivalent(String text) {
        if (text == null) return "";
        String key = REVERSE.get(text);
        if (key == null) {
            String active = activeTag();
            Map<String, String> current = tableFor(active);
            if (current != null) {
                for (Map.Entry<String, String> entry : current.entrySet()) {
                    if (text.equals(entry.getValue())) { key = entry.getKey(); break; }
                }
            }
        }
        if (key == null) {
            for (String tag : SUPPORTED) {
                Map<String, String> table = tableFor(tag);
                if (table == null) continue;
                for (Map.Entry<String, String> entry : table.entrySet()) {
                    if (text.equals(entry.getValue())) { key = entry.getKey(); break; }
                }
                if (key != null) break;
            }
        }
        if (key != null) {
            String value = EN.get(key);
            if (value != null) return value;
        }
        return text;
    }

    /** True when the key exists in every supported locale. */
    static boolean hasAllTranslations(String key) {
        if (!EN.containsKey(key)) return false;
        for (String tag : SUPPORTED) {
            Map<String, String> table = tableFor(tag);
            if (table == null || !table.containsKey(key)) return false;
        }
        return true;
    }

    private static String persistedSetting() {
        java.util.function.Supplier<String> source = settingSource;
        try {
            String value = source == null ? null : source.get();
            return value == null ? AUTO : value;
        } catch (RuntimeException unavailable) {
            return AUTO;
        }
    }

    private static volatile java.util.function.Supplier<String> settingSource;

    /** Supplies the current saved {@code ui_language} value; set by Control at startup. */
    public static void settingSource(java.util.function.Supplier<String> source) {
        settingSource = source;
    }
}
