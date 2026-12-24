package dev.pgrazor;

import java.util.Locale;
import java.util.Map;

/** Host-JVM check that Russian SettingsPanel text wraps inside compact UiViewportPolicy bounds. */
public final class I18nLayoutTest {
    private static void check(boolean ok, String label) {
        if (!ok) throw new AssertionError(label);
    }

    public static void main(String[] args) {
        // 240dp compact viewport minus 12dp outer gutters and 24dp row/card padding.
        float compactWidth = 240f - 2f * 12f;
        float textWidth = compactWidth - 24f;
        float glyph15 = 15f * 0.58f;
        check(UiViewportPolicy.fit(1f, 216, 400, 216, 720) == 1f, "compact panel fits viewport");
        check(UiViewportPolicy.clamp(12f, 12, 228, 216) == 12f, "panel stays inside gutters");
        check(UiViewportPolicy.menuExtent(196, 216, 1f) == 196, "menu extent inside compact bounds");

        int checked = 0;
        for (Map.Entry<String, String> entry : I18n.tableFor("ru").entrySet()) {
            String value = entry.getValue();
            int normal = UiViewportPolicy.wrappedLines(value, textWidth, glyph15);
            int enlarged = UiViewportPolicy.wrappedLines(value, textWidth, glyph15 * 3f);
            check(normal >= 1 && normal < 500, "Russian wrap normal: " + entry.getKey());
            check(enlarged >= 1 && enlarged < 2000, "Russian wrap enlarged: " + entry.getKey());
            check(UiViewportPolicy.wrappedLines(value, textWidth - 40f, glyph15 * 3f) >= enlarged,
                  "narrower bounds never reduce lines: " + entry.getKey());
            checked++;
        }
        String spoof = I18n.t("ru", Locale.US, "location_spoofing");
        check(UiViewportPolicy.wrappedLines(spoof, textWidth, glyph15) <= 2, "short Russian label fits in two lines");
        check(UiViewportPolicy.wrappedLines(spoof, textWidth, glyph15 * 3f) > 2, "Russian label wraps when text is large");
        String caption = I18n.t("ru", Locale.US, "set_spoof_off_caption");
        check(UiViewportPolicy.wrappedLines(caption, textWidth, glyph15 * 3f) > 10, "Russian caption wraps without clipping");
        System.out.println("PASS i18n layout: " + checked + " Russian strings wrap in compact UiViewportPolicy bounds");
    }
}
