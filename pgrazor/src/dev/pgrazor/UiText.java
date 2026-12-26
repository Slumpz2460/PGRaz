package dev.pgrazor;

import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Non-breaking status string table for new Auto PvP / GBL / Team Leader statuses.
 *
 * <p>The app has no res/values localization maps (programmatic UI only), so existing
 * strings and the localized league labels in native gbl_league.h stay untouched. New
 * status strings live here as explicit keys with an English default, translations where
 * available (German, Spanish) and an explicit fallback to English for every other
 * supported device locale. A missing key returns the key itself, never null.
 */
final class UiText {
    private UiText() {}

    static final String KEY_AUTO_PVP_TEAM_PRESERVED = "status.auto_pvp.team_preserved";
    static final String KEY_AUTO_PVP_LEAGUE_PRESERVED = "status.auto_pvp.league_preserved";
    static final String KEY_AUTO_PVP_STALE_SESSION_CLEARED = "status.auto_pvp.stale_session_cleared";
    static final String KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO =
            "status.team_leader.unsupported_null_method_info";
    static final String KEY_TEAM_LEADER_MANUAL_FALLBACK = "status.team_leader.manual_fallback";
    static final String KEY_GBL_COMBAT_OVERLAYS_SUPPRESSED = "status.gbl.combat_overlays_suppressed";
    static final String KEY_GBL_OVERLAY_COLLAPSED_CLEARED = "status.gbl.overlay_collapsed_cleared";

    /** Device locales supported by the fallback table (unlisted locales also fall back to en). */
    static final String[] SUPPORTED_LOCALES = {"en", "de", "es", "fr", "it", "ja", "ko", "pt", "ru", "zh"};

    private static final Map<String, String> EN;
    private static final Map<String, Map<String, String>> TRANSLATIONS;

    static {
        Map<String, String> en = new HashMap<String, String>();
        en.put(KEY_AUTO_PVP_TEAM_PRESERVED, "Preserved the selected pre-made party");
        en.put(KEY_AUTO_PVP_LEAGUE_PRESERVED, "Kept the selected league; skipped league rotation");
        en.put(KEY_AUTO_PVP_STALE_SESSION_CLEARED, "Stopped stale session (native token inactive)");
        en.put(KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO,
                "Unsupported in this PGRazor build: null_method_info (Team Leader RPC MethodInfo missing)");
        en.put(KEY_TEAM_LEADER_MANUAL_FALLBACK,
                "Fall back to the standard Team Leader battle: Battle > Team Leader.");
        en.put(KEY_GBL_COMBAT_OVERLAYS_SUPPRESSED, "Floating controls hidden during combat");
        en.put(KEY_GBL_OVERLAY_COLLAPSED_CLEARED, "Cleared stale collapsed flag");
        EN = Collections.unmodifiableMap(en);

        Map<String, Map<String, String>> all = new HashMap<String, Map<String, String>>();
        all.put("en", EN);
        Map<String, String> de = new HashMap<String, String>();
        de.put(KEY_AUTO_PVP_TEAM_PRESERVED, "Ausgew\u00e4hltes vorbereitetes Team beibehalten");
        de.put(KEY_AUTO_PVP_LEAGUE_PRESERVED, "Ausgew\u00e4hlte Liga beibehalten; Ligarotation \u00fcbersprungen");
        de.put(KEY_AUTO_PVP_STALE_SESSION_CLEARED, "Veraltete Sitzung beendet (nativer Token inaktiv)");
        de.put(KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO,
                "In diesem PGRazor-Build nicht unterst\u00fctzt: null_method_info (Team-Leader-RPC-MethodInfo fehlt)");
        de.put(KEY_TEAM_LEADER_MANUAL_FALLBACK,
                "Wechsle zum normalen Team-Leader-Kampf: Kampf > Team-Leader.");
        de.put(KEY_GBL_COMBAT_OVERLAYS_SUPPRESSED, "Schwebende Bedienelemente im Kampf ausgeblendet");
        de.put(KEY_GBL_OVERLAY_COLLAPSED_CLEARED, "Veraltetes Einklapp-Flag gel\u00f6scht");
        all.put("de", Collections.unmodifiableMap(de));
        Map<String, String> es = new HashMap<String, String>();
        es.put(KEY_AUTO_PVP_TEAM_PRESERVED, "Se mantuvo el equipo preparado seleccionado");
        es.put(KEY_AUTO_PVP_LEAGUE_PRESERVED, "Se mantuvo la liga seleccionada; rotaci\u00f3n omitida");
        es.put(KEY_AUTO_PVP_STALE_SESSION_CLEARED, "Sesi\u00f3n obsoleta detenida (token nativo inactivo)");
        es.put(KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO,
                "No compatible con esta compilaci\u00f3n de PGRazor: null_method_info (falta MethodInfo de RPC del L\u00edder)");
        es.put(KEY_TEAM_LEADER_MANUAL_FALLBACK,
                "Usa el combate est\u00e1ndar contra el L\u00edder: Combate > L\u00edder.");
        es.put(KEY_GBL_COMBAT_OVERLAYS_SUPPRESSED, "Controles flotantes ocultos durante el combate");
        es.put(KEY_GBL_OVERLAY_COLLAPSED_CLEARED, "Indicador de plegado obsoleto borrado");
        all.put("es", Collections.unmodifiableMap(es));
        TRANSLATIONS = Collections.unmodifiableMap(all);
    }

    private static String normalize(String locale) {
        if (locale == null) return "en";
        String clean = locale.trim().toLowerCase(Locale.US);
        int cut = clean.indexOf('_');
        if (cut < 0) cut = clean.indexOf('-');
        if (cut >= 0) clean = clean.substring(0, cut);
        return clean.isEmpty() ? "en" : clean;
    }

    /** Returns the localized text, or the English default, or the key itself when unknown. */
    static String get(String locale, String key) {
        if (key == null) return "";
        Map<String, String> map = TRANSLATIONS.get(normalize(locale));
        String value = map == null ? null : map.get(key);
        if (value == null) value = EN.get(key);
        return value == null ? key : value;
    }

    static String t(String key) {
        return get(Locale.getDefault().getLanguage(), key);
    }

    static boolean hasKey(String key) {
        return key != null && EN.containsKey(key);
    }

    static Set<String> keys() {
        return new HashSet<String>(EN.keySet());
    }

    static Set<String> localesWithTranslations() {
        return new HashSet<String>(TRANSLATIONS.keySet());
    }
}
