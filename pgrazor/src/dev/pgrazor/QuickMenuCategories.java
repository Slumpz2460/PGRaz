package dev.pgrazor;

import java.util.ArrayList;
import java.util.List;

/**
 * Collapsible sections for the R quick menu. Entry IDs are the append-only positions in
 * QuickMenu.CUSTOMIZABLE; saved entry order, visibility bits and every feature setting are unchanged.
 */
final class QuickMenuCategories {
    static final int MOVEMENT = 0, CATCH_GIFTS = 1, OVERLAY = 2, SYSTEM = 3, COUNT = 4;
    static final String[] LABELS = {"Movement", "Catch & Gifts", "Overlay", "System"};

    private QuickMenuCategories() {}

    static int categoryFor(int id) {
        switch (id) {
            case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 14:
                return MOVEMENT;
            case 13: case 15: case 16: case 17:
                return CATCH_GIFTS;
            case 9: case 10: case 11: case 12: case 18: case 19:
                return OVERLAY;
            case 8: case 20:
                return SYSTEM;
            default:
                throw new IllegalArgumentException("Unknown quick-menu entry: " + id);
        }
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
