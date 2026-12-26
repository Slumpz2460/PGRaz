package dev.pgrazor;

/** Localization completeness/fallback checks for the new status string table. */
public final class UiTextTest {
    public static void main(String[] args) {
        int failures = 0;
        final String[] allKeys = {
            UiText.KEY_AUTO_PVP_TEAM_PRESERVED,
            UiText.KEY_AUTO_PVP_LEAGUE_PRESERVED,
            UiText.KEY_AUTO_PVP_STALE_SESSION_CLEARED,
            UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO,
            UiText.KEY_TEAM_LEADER_MANUAL_FALLBACK,
            UiText.KEY_GBL_COMBAT_OVERLAYS_SUPPRESSED,
            UiText.KEY_GBL_OVERLAY_COLLAPSED_CLEARED
        };
        for (String key : allKeys) {
            if (!UiText.hasKey(key)) {
                System.out.println("FAIL missing default key: " + key);
                failures++;
            }
        }
        for (String locale : UiText.SUPPORTED_LOCALES) {
            for (String key : allKeys) {
                String text = UiText.get(locale, key);
                if (text == null || text.trim().isEmpty() || text.equals(key)) {
                    System.out.println("FAIL locale " + locale + " key " + key + " -> " + text);
                    failures++;
                }
            }
        }
        // Explicit fallback: an unsupported locale and a regional tag resolve to English.
        String fallback = UiText.get("xx", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO);
        if (!fallback.equals(UiText.get("en", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO))) {
            System.out.println("FAIL unknown locale does not fall back to English");
            failures++;
        }
        if (!UiText.get("de_DE", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO)
                .equals(UiText.get("de", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO))) {
            System.out.println("FAIL regional tag de_DE does not resolve to de");
            failures++;
        }
        // Translations exist for German and Spanish and keep the null_method_info key name.
        if (!UiText.get("de", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO).contains("null_method_info")
                || !UiText.get("es", UiText.KEY_TEAM_LEADER_UNSUPPORTED_NULL_METHOD_INFO).contains("null_method_info")) {
            System.out.println("FAIL translations lost the null_method_info token");
            failures++;
        }
        if (!UiText.localesWithTranslations().contains("en")
                || !UiText.localesWithTranslations().contains("de")
                || !UiText.localesWithTranslations().contains("es")) {
            System.out.println("FAIL expected en/de/es translation maps");
            failures++;
        }
        // Unknown key returns the key itself (never null/empty).
        if (!"status.unknown.key".equals(UiText.get("en", "status.unknown.key"))) {
            System.out.println("FAIL unknown key must return the key");
            failures++;
        }
        if (failures > 0) {
            System.out.println("UiTextTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("UiTextTest: OK");
    }
}
