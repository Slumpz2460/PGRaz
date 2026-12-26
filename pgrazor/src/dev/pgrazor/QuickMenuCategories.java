package dev.pgrazor;

import java.util.ArrayList;
import java.util.List;

/**
 * Fixed sections for the R quick menu. Entry IDs are the append-only positions in
 * QuickMenu.CUSTOMIZABLE; saved entry order, visibility bits and every feature setting are unchanged.
 * Every entry routes strictly into one section no matter how the user reorders or swaps it.
 */
final class QuickMenuCategories {
    static final int MOVEMENT = 0, CATCHING = 1, AUTOMATION = 2, EVENTS_GIFTING = 3,
            OVERLAY_HUD = 4, SYSTEM = 5, COUNT = 6;
    static final String[] LABELS = {"Movement", "Catching", "Automation", "Events-Gifting",
            "Overlay-HUD", "System"};
    static final String[] LABEL_KEYS = {"qm_section_movement", "qm_section_catching",
            "qm_section_automation", "qm_section_events_gifting", "qm_section_overlay_hud",
            "qm_section_system"};

    private QuickMenuCategories() {}

    static int categoryFor(int id) {
        switch (id) {
            // Movement: Map, Walk, Autowalk, In-game Routes, Feeds, Favorites, Hotspots,
            // Teleport (append-only id 7) and Game map tap.
            case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 14:
                return MOVEMENT;
            // Catching: Research (catch-related tasks), Auto throw and Transfer catches.
            case 11: case 13: case 17:
                return CATCHING;
            // Automation: Automation and Autopilot: shinies only.
            case 10: case 16:
                return AUTOMATION;
            // Events-Gifting: Events and Send & Open Gifts.
            case 9: case 15:
                return EVENTS_GIFTING;
            // Overlay-HUD: Hide overlay, Mini window and HUD.
            case 12: case 18: case 19:
                return OVERLAY_HUD;
            // System: Switch account (when enabled) and Settings (always last).
            case 8: case 20:
                return SYSTEM;
            default:
                throw new IllegalArgumentException("Unknown quick-menu entry: " + id);
        }
    }

    static String labelKey(int category) {
        return category >= 0 && category < LABEL_KEYS.length ? LABEL_KEYS[category] : LABEL_KEYS[0];
    }

    static List<List<Integer>> grouped(int[] order, int settingsId) {
        List<List<Integer>> groups = new ArrayList<>();
        for (int i = 0; i < COUNT; i++) groups.add(new ArrayList<>());
        if (order != null) {
            boolean[] seen = new boolean[settingsId];
            for (int id : order) {
                if (id < 0 || id >= settingsId || seen[id]) continue;
                seen[id] = true;
                groups.get(categoryFor(id)).add(id);
            }
        }
        groups.get(SYSTEM).add(settingsId);
        return groups;
    }
}
